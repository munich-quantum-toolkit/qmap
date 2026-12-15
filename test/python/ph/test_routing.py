# Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
# Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
# All rights reserved.
#
# SPDX-License-Identifier: MIT
#
# Licensed under the MIT License

"""Tests for the photonic MZI-mesh routing module."""

import itertools
import math

import pytest

torch = pytest.importorskip("torch")

import rustworkx as rx

from mqt.qmap.ph.graph import construct_photon_graph, determine_routing_fidelities
from mqt.qmap.ph.mesh import mzi_top_modes
from mqt.qmap.ph.routing import (
    MaskState,
    PhotonRouting,
    get_best_route,
    infer_input_and_output_ports,
    input_port_score,
    route_photons,
    route_to_movement_mask,
    select_input_ports,
    select_output_window,
)

# Equal reflectivities pass light straight through without loss but cross poorly.
PERFECT_BAR = [0.1, 0.1]
# Complementary reflectivities cross without loss but pass straight through poorly.
PERFECT_CROSS = [0.1, 0.9]
# Zero reflectivities never cross.
NO_CROSS = [0.0, 0.0]
IDEAL = [0.5, 0.5]


def _uniform_chip(chip_dim: int, pair: list[float]) -> list[float]:
    """Return reflectivities with the same in/out pair for every MZI of the chip."""
    return pair * (chip_dim * (chip_dim - 1) // 2)


def _random_chip(chip_dim: int, seed: int) -> tuple[list[float], list[float], list[float]]:
    """Return seeded input and output transmissions in ``[0.5, 1]`` and reflectivities near 0.5."""
    generator = torch.Generator().manual_seed(seed)
    reflectivities = 0.35 + 0.3 * torch.rand(chip_dim * (chip_dim - 1), generator=generator, dtype=torch.float64)
    transmissions = 0.5 + 0.5 * torch.rand(2, chip_dim, generator=generator, dtype=torch.float64)
    return transmissions[0].tolist(), transmissions[1].tolist(), reflectivities.tolist()


def _grid_chip(chip_dim: int, routing_grid: list[str]) -> list[float]:
    """Return reflectivities from one letter per routing-region MZI: ``b`` for PERFECT_BAR, ``c`` for PERFECT_CROSS.

    The computation zone and every layer after the grid use PERFECT_BAR.
    """
    reflectivities: list[float] = []
    for layer in range(chip_dim):
        tops = mzi_top_modes(chip_dim, layer)
        letters = routing_grid[layer] if layer < len(routing_grid) else "b" * len(tops)
        assert len(letters) == len(tops)
        for letter in letters:
            reflectivities += PERFECT_CROSS if letter == "c" else PERFECT_BAR
    return reflectivities


def _route_mzis(route: list[int], chip_dim: int) -> set[tuple[int, int]]:
    """Return ``(layer, upper mode)`` of every MZI that a route passes, from the mesh pairing alone."""
    mzis = set()
    for layer, mode in enumerate(route[:-1]):
        mzis.update((layer, top) for top in mzi_top_modes(chip_dim, layer) if mode in {top, top + 1})
    return mzis


def _all_routes(chip_dim: int, target_dim: int, input_port: int, exit_mode: int) -> list[list[int]]:
    """Enumerate every bar/cross sequence from ``input_port`` to ``exit_mode``."""
    routes = [[input_port]]
    for layer in range(chip_dim - target_dim):
        tops = mzi_top_modes(chip_dim, layer)
        extended = []
        for route in routes:
            mode = route[-1]
            partners = [2 * top + 1 - mode for top in tops if mode in {top, top + 1}]
            extended.extend([*route, next_mode] for next_mode in [mode, *partners])
        routes = extended
    return [route for route in routes if route[-1] == exit_mode]


def _assert_valid_routing(routing: PhotonRouting, chip_dim: int, target_dim: int) -> None:
    """Assert valid steps, no shared MZI, and an entry on every second zone mode."""
    assert len(routing.routes) == target_dim // 2
    assert all(len(route) == chip_dim - target_dim + 1 for route in routing.routes)
    used: set[tuple[int, int]] = set()
    for route in routing.routes:
        mzis = _route_mzis(route, chip_dim)
        assert not used & mzis
        used |= mzis
    parity = routing.routes[0][-1] - routing.zone_start
    assert parity in {0, 1}
    exits = [route[-1] for route in routing.routes]
    assert exits == list(range(routing.zone_start + parity, routing.zone_start + target_dim, 2))
    # The mask builder rejects any step that is neither a bar nor an MZI cross.
    route_to_movement_mask(routing, chip_dim, target_dim)


def test_ports_follow_routes() -> None:
    """Input ports are the first route modes; output ports are the computation zone."""
    routing = PhotonRouting(routes=[[1, 1, 2], [4, 4, 4]], zone_start=1)
    assert infer_input_and_output_ports(routing, target_dim=4) == ([1, 4], [1, 2, 3, 4])


class TestSelectOutputWindow:
    """Tests for select_output_window."""

    @staticmethod
    def test_selects_highest_transmission_product() -> None:
        """The window with the highest product wins, even without the highest single mode."""
        assert select_output_window([1.0, 0.5, 0.9, 0.9, 0.9, 0.2], target_dim=2) == 2

    @staticmethod
    def test_tie_selects_upper_window() -> None:
        """Equal products select the window with the lowest start mode."""
        assert select_output_window([1.0] * 6, target_dim=4) == 0
        # Both windows have the exact product 0.03125, but their log sums differ by rounding.
        assert select_output_window([0.5, 0.0625, 0.0, 0.25, 0.125, 0.0], target_dim=2) == 0

    @staticmethod
    def test_small_transmissions_do_not_underflow() -> None:
        """Window products below the smallest float still rank by transmission."""
        assert select_output_window([1e-100] * 6, target_dim=4) == 0
        assert select_output_window([1e-100] * 4 + [1e-90] * 2, target_dim=4) == 2

    @staticmethod
    def test_zero_transmission_raises() -> None:
        """A chip without a transmitting window has no valid computation zone."""
        with pytest.raises(ValueError, match="No route with nonzero transmission"):
            select_output_window([0.0, 1.0, 0.0, 1.0], target_dim=2)


@pytest.mark.parametrize(
    ("mode", "distance"),
    [(0, 3), (2, 1), (3, 0), (6, 0), (7, 1), (9, 3)],
)
def test_input_port_score_counts_modes_to_zone(mode: int, distance: int) -> None:
    """A port scores ``t * w**h`` with ``h`` modes between the port and the zone (modes 3 to 6)."""
    assert input_port_score(0.8, mode, zone_start=3, target_dim=4, cross_weight=0.9) == pytest.approx(
        0.8 * 0.9**distance
    )


class TestSelectInputPorts:
    """Tests for select_input_ports."""

    @staticmethod
    def test_one_port_per_first_layer_mzi() -> None:
        """Two photons never enter the same first-layer MZI, even if both of its modes transmit best."""
        transmissions = [0.5, 0.6, 1.0, 1.0, 0.7, 0.4]
        assert select_input_ports(transmissions, 2, zone_start=2, target_dim=2, cross_weight=1.0) == [2, 4]

    @staticmethod
    def test_distance_discount_prefers_close_port() -> None:
        """A strong port far from the zone loses to a slightly weaker port next to the zone."""
        transmissions = [1.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.95, 0.0]
        assert select_input_ports(transmissions, 1, zone_start=6, target_dim=2, cross_weight=0.98) == [6]
        assert select_input_ports(transmissions, 1, zone_start=6, target_dim=2, cross_weight=1.0) == [0]

    @staticmethod
    def test_ports_are_sorted_by_mode() -> None:
        """Ports are returned from the upper mode to the lower mode, not by score."""
        transmissions = [0.6, 0.0, 0.7, 0.0, 0.9, 0.0, 0.8, 0.0]
        assert select_input_ports(transmissions, 3, zone_start=2, target_dim=6, cross_weight=1.0) == [2, 4, 6]

    @staticmethod
    def test_small_cross_weight_does_not_underflow() -> None:
        """Scores below the smallest float still prefer the port closer to the zone."""
        transmissions = [1.0, 0.0, 1.0, 0.0, 0.0, 0.0]
        assert select_input_ports(transmissions, 1, zone_start=4, target_dim=2, cross_weight=1e-200) == [2]

    @staticmethod
    def test_too_few_transmitting_ports_raises() -> None:
        """Each photon needs a port with nonzero transmission."""
        with pytest.raises(ValueError, match="No route with nonzero transmission"):
            select_input_ports([1.0, 1.0, 0.0, 0.0], 2, zone_start=0, target_dim=2, cross_weight=1.0)


class TestRoutePhotons:
    """Tests for route_photons."""

    @staticmethod
    def test_upper_photon_selects_entry_parity() -> None:
        """With lossless bars the upper photon stays on its port and fixes the entry mode of the next photon."""
        input_transmission = [0.0, 1.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0]
        output_transmission = [1.0, 1.0, 1.0, 1.0, 0.5, 0.5, 0.5, 0.5]
        routing = route_photons(8, 4, input_transmission, output_transmission, _uniform_chip(8, PERFECT_BAR))
        assert routing.zone_start == 0
        assert routing.routes == [[1, 1, 1, 1, 1], [3, 3, 3, 3, 3]]

    @staticmethod
    def test_later_photon_avoids_mzis_of_earlier_photon() -> None:
        """The lower photon detours when its cheapest route shares an MZI with the upper photon.

        Only the MZIs on modes 6 and 7 in layer 2 and on modes 5 and 6 in layer
        3 cross without loss.
        """
        chip_dim, target_dim = 8, 4
        reflectivities = _grid_chip(chip_dim, ["bbbb", "bbb", "bbbc", "bbc"])
        input_transmission = [0.0, 0.0, 1.0, 0.0, 1.0, 0.0, 0.0, 0.0]
        output_transmission = [0.5] * 4 + [1.0] * 4
        routing = route_photons(chip_dim, target_dim, input_transmission, output_transmission, reflectivities, 1.0)
        _assert_valid_routing(routing, chip_dim, target_dim)
        upper, lower = routing.routes

        bar, cross = determine_routing_fidelities(reflectivities, chip_dim)
        free_graph = construct_photon_graph(chip_dim, target_dim, lower[0], [lower[-1]], set(), bar, cross, 0.001)
        free_route = get_best_route(free_graph.graph, free_graph.layers)[0][1:-1]
        assert _route_mzis(free_route, chip_dim) & _route_mzis(upper, chip_dim)
        assert not _route_mzis(lower, chip_dim) & _route_mzis(upper, chip_dim)

    @staticmethod
    def test_other_entry_mode_when_preferred_one_blocks_lower_photon() -> None:
        """The upper photon enters on the second zone mode if the first one leaves the lower photon no route.

        With lossless bars the upper photon prefers to stay on mode 0. Two
        routing layers cannot carry the lower photon from mode 5 to mode 2, so
        the photons enter on modes 1 and 3.
        """
        input_transmission = [1.0, 0.0, 0.0, 0.0, 0.0, 1.0]
        output_transmission = [1.0, 1.0, 1.0, 1.0, 0.5, 0.5]
        routing = route_photons(6, 4, input_transmission, output_transmission, _uniform_chip(6, PERFECT_BAR))
        assert routing.zone_start == 0
        assert routing.routes == [[0, 1, 1], [5, 4, 3]]

    @staticmethod
    def test_upper_photon_leaves_room_for_lower_photon() -> None:
        """The router finds MZI-disjoint routes although the cheapest upper route blocks the lower photon.

        For both entry modes, every route of the lower photon shares an MZI
        with the cheapest route of the upper photon.
        """
        chip_dim, target_dim = 10, 4
        reflectivities = _grid_chip(chip_dim, ["bcbcb", "bcbc", "bbbbb", "cbbb", "ccbcc", "cbbb"])
        input_transmission = [1.0 if mode in {6, 9} else 0.0 for mode in range(chip_dim)]
        output_transmission = [1.0 if 5 <= mode < 9 else 0.5 for mode in range(chip_dim)]
        bar, cross = determine_routing_fidelities(reflectivities, chip_dim)
        for first_exit in (5, 6):
            upper_graph = construct_photon_graph(chip_dim, target_dim, 6, [first_exit], set(), bar, cross)
            upper = get_best_route(upper_graph.graph, upper_graph.layers)[0][1:-1]
            lower_routes = _all_routes(chip_dim, target_dim, 9, first_exit + 2)
            assert all(_route_mzis(route, chip_dim) & _route_mzis(upper, chip_dim) for route in lower_routes)

        routing = route_photons(chip_dim, target_dim, input_transmission, output_transmission, reflectivities, 1.0)
        assert routing.zone_start == 5
        assert [route[0] for route in routing.routes] == [6, 9]
        _assert_valid_routing(routing, chip_dim, target_dim)

    @staticmethod
    def test_joint_search_routes_three_photons_with_missing_transitions() -> None:
        """The second pass finds MZI-disjoint routes on a chip where some MZIs lack a bar or a cross step.

        Reflectivities ``(0, 1)`` remove the bar step and ``(0, 0)`` remove the
        cross step. The routes of the three photons must interlock, which a
        pass that commits to one route per photon can miss.
        """
        chip_dim, target_dim = 12, 6
        no_bar = {(2, 4), (2, 6), (4, 6)}
        no_cross = {(3, 7), (4, 2), (4, 8), (5, 1)}
        reflectivities: list[float] = []
        for layer in range(chip_dim):
            for top in mzi_top_modes(chip_dim, layer):
                reflectivities += (
                    [0.0, 1.0] if (layer, top) in no_bar else NO_CROSS if (layer, top) in no_cross else IDEAL
                )
        input_transmission = [1.0 if mode in {0, 5, 6} else 0.0 for mode in range(chip_dim)]
        output_transmission = [1.0 if 2 <= mode < 8 else 0.0 for mode in range(chip_dim)]
        routing = route_photons(
            chip_dim, target_dim, input_transmission, output_transmission, reflectivities, 1.0, lateness_weight=0.001
        )
        assert routing.zone_start == 2
        assert [route[0] for route in routing.routes] == [0, 5, 6]
        _assert_valid_routing(routing, chip_dim, target_dim)
        bar, cross = determine_routing_fidelities(reflectivities, chip_dim)
        for route in routing.routes:
            graph = construct_photon_graph(chip_dim, target_dim, route[0], [route[-1]], set(), bar, cross)
            nodes = [graph.layers[boundary + 1][mode] for boundary, mode in enumerate(route)]
            assert all(itertools.starmap(graph.graph.has_edge, itertools.pairwise(nodes)))

    @staticmethod
    @pytest.mark.parametrize(("chip_dim", "target_dim"), [(6, 4), (8, 4), (10, 4), (10, 6)])
    @pytest.mark.parametrize("seed", range(10))
    def test_finds_disjoint_routes_on_random_chips(chip_dim: int, target_dim: int, seed: int) -> None:
        """On random chips, an exhaustive search finds MZI-disjoint routes for the selected ports, and so does the router.

        The routes use valid steps, share no MZI, and enter every second zone mode.
        """
        input_transmission, output_transmission, reflectivities = _random_chip(chip_dim, seed)
        _bar, cross = determine_routing_fidelities(reflectivities, chip_dim)
        zone_start = select_output_window(output_transmission, target_dim)
        ports = select_input_ports(input_transmission, target_dim // 2, zone_start, target_dim, sum(cross) / len(cross))

        def disjoint_routes_exist(first_exit: int) -> bool:
            candidates = [
                _all_routes(chip_dim, target_dim, port, first_exit + 2 * photon) for photon, port in enumerate(ports)
            ]
            for routes in itertools.product(*candidates):
                mzis = [_route_mzis(route, chip_dim) for route in routes]
                if all(a.isdisjoint(b) for a, b in itertools.combinations(mzis, 2)):
                    return True
            return False

        assert any(disjoint_routes_exist(first_exit) for first_exit in (zone_start, zone_start + 1))
        routing = route_photons(chip_dim, target_dim, input_transmission, output_transmission, reflectivities)
        assert routing.zone_start == zone_start
        assert [route[0] for route in routing.routes] == ports
        _assert_valid_routing(routing, chip_dim, target_dim)

    @staticmethod
    def test_lateness_weight_moves_crosses_toward_zone() -> None:
        """On a lossless chip a positive lateness weight puts all crosses into the last routing layers."""
        chip_dim, target_dim = 8, 2
        input_transmission = [1.0] + [0.0] * 7
        output_transmission = [0.5, 0.5, 0.5, 0.5, 1.0, 1.0, 0.5, 0.5]
        routing = route_photons(
            chip_dim, target_dim, input_transmission, output_transmission, _uniform_chip(8, IDEAL), lateness_weight=0.01
        )
        (route,) = routing.routes
        cross_layers = [layer for layer in range(chip_dim - target_dim) if route[layer] != route[layer + 1]]
        assert route[-1] == 4
        assert cross_layers == [2, 3, 4, 5]

    @staticmethod
    def test_photons_that_only_route_alone_raise() -> None:
        """Two photons that each reach the zone alone, but not together, have no routing.

        In the routing grid, ``n`` marks an MZI without a cross step, ``x`` an
        MZI without a bar step, and ``i`` an ideal MZI.
        """
        chip_dim, target_dim = 8, 4
        pairs = {"n": NO_CROSS, "x": [0.0, 1.0], "i": IDEAL}
        grid = ["nxnx", "nni", "nixi", "nnx"]
        reflectivities: list[float] = []
        for layer in range(chip_dim):
            letters = grid[layer] if layer < len(grid) else "i" * len(mzi_top_modes(chip_dim, layer))
            for letter in letters:
                reflectivities += pairs[letter]
        input_transmission = [1.0 if mode in {1, 3} else 0.0 for mode in range(chip_dim)]
        output_transmission = [1.0] * 4 + [0.5] * 4
        bar, cross = determine_routing_fidelities(reflectivities, chip_dim)
        for photon, port in enumerate([1, 3]):
            graph = construct_photon_graph(chip_dim, target_dim, port, [1 + 2 * photon], set(), bar, cross)
            assert get_best_route(graph.graph, graph.layers)[0]
        with pytest.raises(ValueError, match="No MZI-disjoint routes with nonzero transmission"):
            route_photons(chip_dim, target_dim, input_transmission, output_transmission, reflectivities, 1.0)

    @staticmethod
    def test_unroutable_photon_raises() -> None:
        """A photon that must cross to reach the zone fails on a chip without crosses."""
        with pytest.raises(ValueError, match="No MZI-disjoint routes with nonzero transmission"):
            route_photons(
                4, 2, [1.0, 0.0, 0.0, 0.0], [0.0, 0.0, 1.0, 1.0], _uniform_chip(4, NO_CROSS), cross_weight=1.0
            )


class TestGetBestRoute:
    """Tests for get_best_route."""

    @staticmethod
    def test_returns_relative_indices_and_cost() -> None:
        """The cheapest path is returned as positions within each layer."""
        graph = rx.PyDiGraph()
        source, a, b, sink = graph.add_nodes_from(["source", 0, 1, "sink"])
        graph.add_edges_from([(source, a, 0.5), (source, b, 0.2), (a, sink, 0.0), (b, sink, 0.1)])
        route, cost = get_best_route(graph, [[source], [a, b], [sink]])
        assert route == [0, 1, 0]
        assert cost == pytest.approx(0.3)

    @staticmethod
    def test_unreachable_sink_returns_empty_route() -> None:
        """A sink without a finite path yields no route."""
        graph = rx.PyDiGraph()
        source, middle, sink = graph.add_nodes_from(["source", 0, "sink"])
        graph.add_edge(source, middle, 0.0)
        edge = graph.add_edge(middle, sink, math.inf)
        assert get_best_route(graph, [[source], [middle], [sink]]) == ([], math.inf)
        graph.remove_edge_from_index(edge)
        assert get_best_route(graph, [[source], [middle], [sink]]) == ([], math.inf)


class TestRouteToMovementMask:
    """Tests for route_to_movement_mask."""

    @staticmethod
    def test_marks_crossed_mzis_and_zone() -> None:
        """Crossed MZIs are CROSS, other routing MZIs are BAR, and zone-edge MZIs are virtual phase shifters."""
        routing = PhotonRouting(routes=[[0, 1, 2, 2, 2]], zone_start=2)
        mask = route_to_movement_mask(routing, chip_dim=6, target_dim=2)
        assert mask.tolist() == [
            [MaskState.CROSS, MaskState.BAR, MaskState.BAR, MaskState.BAR, MaskState.BAR, MaskState.BAR],
            [MaskState.CROSS, MaskState.CROSS, MaskState.BAR, MaskState.BAR, MaskState.BAR, MaskState.BOT_ONLY],
            [MaskState.BAR, MaskState.CROSS, MaskState.BAR, MaskState.BAR, MaskState.MZI, MaskState.BOT_ONLY],
            [MaskState.BAR, MaskState.BAR, MaskState.BAR, MaskState.BAR, MaskState.MZI, MaskState.TOP_ONLY],
            [MaskState.BAR, MaskState.BAR, MaskState.BAR, MaskState.BAR, MaskState.BAR, MaskState.TOP_ONLY],
            [MaskState.BAR, MaskState.BAR, MaskState.BAR, MaskState.BAR, MaskState.BAR, MaskState.BAR],
        ]

    @staticmethod
    @pytest.mark.parametrize("route", [[0, 0, 1], [1, 1, 0], [0, 2, 2]])
    def test_step_must_follow_layer_pairing(route: list[int]) -> None:
        """A step between modes that do not form an MZI pair in that layer is rejected."""
        with pytest.raises(ValueError, match="cross an MZI pair"):
            route_to_movement_mask(PhotonRouting(routes=[route], zone_start=0), chip_dim=4, target_dim=2)
