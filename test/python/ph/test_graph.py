# Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
# Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
# All rights reserved.
#
# SPDX-License-Identifier: MIT
#
# Licensed under the MIT License

"""Tests for the photonic MZI-mesh graph module."""

import math

import pytest

from mqt.qmap.ph.graph import (
    bar_fidelity,
    construct_routing_graph,
    cross_fidelity,
    determine_routing_fidelities,
)
from mqt.qmap.ph.mesh import mzi_top_modes


class TestBarFidelity:
    """Tests for bar_fidelity."""

    @staticmethod
    def test_ideal_bs_gives_one() -> None:
        """Test that ideal 50/50 beam splitters yield bar fidelity 1.0."""
        assert bar_fidelity([0.5, 0.5]) == pytest.approx(1.0)

    @staticmethod
    def test_fully_reflective_gives_one() -> None:
        """Test that fully reflective beam splitters yield bar fidelity 1.0."""
        # Both BSs reflect fully -> bar state transmits all light
        assert bar_fidelity([1.0, 1.0]) == pytest.approx(1.0)

    @staticmethod
    def test_fully_transmissive_gives_one() -> None:
        """Test that fully transmissive beam splitters yield bar fidelity 1.0."""
        # Both BSs transmit fully -> bar state also reaches fidelity 1
        assert bar_fidelity([0.0, 0.0]) == pytest.approx(1.0)

    @staticmethod
    def test_cross_reflectivities_gives_zero() -> None:
        """Test that cross-configured reflectivities yield bar fidelity 0.0."""
        # r0=1, r1=0 -> cross config -> bar fidelity should be 0
        assert bar_fidelity([1.0, 0.0]) == pytest.approx(0.0)

    @staticmethod
    def test_symmetric_value() -> None:
        """Test that bar_fidelity is symmetric under reflectivity swap."""
        # bar_fidelity is symmetric: swapping r0 and r1 gives the same result
        assert bar_fidelity([0.3, 0.7]) == pytest.approx(bar_fidelity([0.7, 0.3]))

    @staticmethod
    def test_returns_float_in_unit_interval() -> None:
        """Test that bar_fidelity returns a value in [0, 1]."""
        result = bar_fidelity([0.45, 0.55])
        assert 0.0 <= result <= 1.0


class TestCrossFidelity:
    """Tests for cross_fidelity."""

    @staticmethod
    def test_ideal_bs_gives_one() -> None:
        """Test that ideal 50/50 beam splitters yield cross fidelity 1.0."""
        assert cross_fidelity([0.5, 0.5]) == pytest.approx(1.0)

    @staticmethod
    def test_fully_reflective_gives_zero() -> None:
        """Test that fully reflective beam splitters yield cross fidelity 0.0."""
        assert cross_fidelity([1.0, 1.0]) == pytest.approx(0.0)

    @staticmethod
    def test_fully_transmissive_gives_zero() -> None:
        """Test that fully transmissive beam splitters yield cross fidelity 0.0."""
        assert cross_fidelity([0.0, 0.0]) == pytest.approx(0.0)

    @staticmethod
    def test_bar_reflectivities_gives_one() -> None:
        """Test that bar-configured reflectivities yield cross fidelity 1.0."""
        # r0=1, r1=0 -> cross state transmits all light
        assert cross_fidelity([1.0, 0.0]) == pytest.approx(1.0)

    @staticmethod
    def test_symmetric_value() -> None:
        """Test that cross_fidelity is symmetric under reflectivity swap."""
        assert cross_fidelity([0.3, 0.7]) == pytest.approx(cross_fidelity([0.7, 0.3]))

    @staticmethod
    def test_complementary_with_bar_at_ideal() -> None:
        """Test that bar and cross fidelity are equal at ideal 50/50 beam splitters."""
        # At ideal BS, both bar and cross fidelity are 1.0
        r = [0.5, 0.5]
        assert bar_fidelity(r) == pytest.approx(cross_fidelity(r))

    @staticmethod
    def test_returns_float_in_unit_interval() -> None:
        """Test that cross_fidelity returns a value in [0, 1]."""
        result = cross_fidelity([0.45, 0.55])
        assert 0.0 <= result <= 1.0


class TestDetermineRoutingFidelities:
    """Tests for determine_routing_fidelities."""

    @staticmethod
    def test_ideal_bs_all_bar_fidelities_are_one(ideal_bs_chip4) -> None:
        """Test that ideal beam splitters yield bar fidelity 1.0 for all MZIs."""
        bar_fids, _ = determine_routing_fidelities(ideal_bs_chip4, chip_dim=4)
        assert all(pytest.approx(1.0) == f for f in bar_fids)

    @staticmethod
    def test_ideal_bs_all_cross_fidelities_are_one(ideal_bs_chip4) -> None:
        """Test that ideal beam splitters yield cross fidelity 1.0 for all MZIs."""
        _, cross_fids = determine_routing_fidelities(ideal_bs_chip4, chip_dim=4)
        assert all(pytest.approx(1.0) == f for f in cross_fids)

    @staticmethod
    def test_correct_number_of_fidelities_chip4(ideal_bs_chip4) -> None:
        """Test that a 4-mode chip produces 6 bar and 6 cross fidelity values."""
        # chip_size=4: 4 layers -> MZIs [2, 1, 2, 1] -> 6 fidelity values each
        bar_fids, cross_fids = determine_routing_fidelities(ideal_bs_chip4, chip_dim=4)
        assert len(bar_fids) == 6
        assert len(cross_fids) == 6

    @staticmethod
    def test_nonideal_bs_bar_fidelities_match_correct_pairs(nonideal_bs_chip4) -> None:
        """Test that each bar fidelity is computed from the correct in/out pair.

        The BS array has layout ``[in0, out0, in1, out1, ...]``, so MZI k uses
        indices ``[2k, 2k+1]``.  Any wrong pairing would produce a different
        fidelity value because the per-MZI reflectivities are all distinct.
        """
        bar_fids, _ = determine_routing_fidelities(nonideal_bs_chip4, chip_dim=4)
        expected = [bar_fidelity([nonideal_bs_chip4[2 * k], nonideal_bs_chip4[2 * k + 1]]) for k in range(6)]
        assert bar_fids == pytest.approx(expected)

    @staticmethod
    def test_nonideal_bs_cross_fidelities_match_correct_pairs(nonideal_bs_chip4) -> None:
        """Test that each cross fidelity is computed from the correct in/out pair."""
        _, cross_fids = determine_routing_fidelities(nonideal_bs_chip4, chip_dim=4)
        expected = [cross_fidelity([nonideal_bs_chip4[2 * k], nonideal_bs_chip4[2 * k + 1]]) for k in range(6)]
        assert cross_fids == pytest.approx(expected)


def _edges(routing_graph) -> dict[tuple[int, int, int], float]:
    """Map ``(boundary, mode, next mode)`` to the edge weight between routing-region boundaries."""
    return {
        (layer, mode, dest): cost
        for layer, modes in enumerate(routing_graph.layers)
        for mode, edges in enumerate(modes)
        for dest, cost in edges
    }


class TestConstructRoutingGraph:
    """Tests for construct_routing_graph."""

    @staticmethod
    @pytest.mark.parametrize(("chip_dim", "target_dim"), [(4, 2), (6, 2), (8, 4)])
    def test_edges_follow_mesh_and_fidelities(chip_dim: int, target_dim: int) -> None:
        """Every mode has a bar edge and an MZI cross edge with ``-log`` fidelity weights."""
        reflectivities = [0.3 + 0.4 * (i % 7) / 7 for i in range(chip_dim * (chip_dim - 1))]
        bar, cross = determine_routing_fidelities(reflectivities, chip_dim)
        routing_graph = construct_routing_graph(chip_dim, target_dim, bar, cross)
        expected = {}
        index = 0
        for layer in range(chip_dim - target_dim):
            tops = mzi_top_modes(chip_dim, layer)
            for top in tops:
                for mode in (top, top + 1):
                    expected[layer, mode, mode] = -math.log(bar[index])
                    expected[layer, mode, 2 * top + 1 - mode] = -math.log(cross[index])
                index += 1
            for mode in set(range(chip_dim)) - {mode for top in tops for mode in (top, top + 1)}:
                expected[layer, mode, mode] = 0.0
        assert _edges(routing_graph) == pytest.approx(expected)

    @staticmethod
    def test_route_respects_endpoints_and_blocked_mzis(ideal_bs_chip4) -> None:
        """Only mode 2 can reach mode 1 from the lower pair in the last layer."""
        graph = construct_routing_graph(4, 2, *determine_routing_fidelities(ideal_bs_chip4, 4))
        assert graph.route(3, [0, 1], set()) == ([3, 2, 1], 0.0)
        assert graph.route(3, [0, 1], {(1, 1)}) == ([], math.inf)
        assert graph.route(3, [3], {(1, 1)}) == ([3, 3, 3], 0.0)
        late = construct_routing_graph(4, 2, *determine_routing_fidelities(ideal_bs_chip4, 4), lateness_weight=0.1)
        assert late.route(3, [1, 3], set()) == ([3, 3, 3], 0.0)
        assert late.route(3, [1], set()) == ([3, 2, 1], 0.1)

    @staticmethod
    def test_zero_fidelity_steps_have_no_edges() -> None:
        """Zero reflectivities give a lossless bar and no cross, so the graph has no cross edge."""
        bar, cross = determine_routing_fidelities([0.0, 0.0] * 6, 4)
        edges = _edges(construct_routing_graph(4, 2, bar, cross))
        assert edges
        assert all(mode == next_mode for _, mode, next_mode in edges)

    @staticmethod
    def test_lateness_weight_charges_early_crosses() -> None:
        """A cross in layer ``l`` costs ``lateness_weight`` extra per later routing layer; bars cost nothing extra."""
        reflectivities = [0.45, 0.55] * 30
        bar, cross = determine_routing_fidelities(reflectivities, 6)
        plain = _edges(construct_routing_graph(6, 2, bar, cross))
        late = _edges(construct_routing_graph(6, 2, bar, cross, lateness_weight=0.1))
        for (layer, mode, next_mode), weight in late.items():
            extra = 0.1 * (3 - layer) if mode != next_mode else 0.0
            assert weight == pytest.approx(plain[layer, mode, next_mode] + extra)
