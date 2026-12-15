# Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
# Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
# All rights reserved.
#
# SPDX-License-Identifier: MIT
#
# Licensed under the MIT License

"""Port selection, photon routing, and movement masks for the photonic compiler."""

from __future__ import annotations

import heapq
import itertools
import math
import operator
import statistics
from dataclasses import dataclass
from enum import IntEnum

import rustworkx as rx
import torch

from .graph import RoutingGraph, construct_photon_graph, determine_routing_fidelities
from .mesh import mzi_top_mode, mzi_top_modes


class MaskState(IntEnum):
    """State codes for every (mode, layer) cell of the movement mask.

    The movement mask guides the phase optimizer: cells in routing layers
    are forced to implement bar or cross operations, while cells in the
    computation zone are free optimization parameters.
    """

    MZI = 0  # Compute: both phases are learnable
    BAR = 1  # Routing: passes light straight through (0, pi)
    CROSS = 2  # Routing: swaps ports (0, 0)
    TOP_ONLY = 3  # Virtual PS: top is param, bottom is top + pi
    BOT_ONLY = 4  # Virtual PS: bottom is param, top is bottom + pi


def get_best_route(
    graph: rx.PyDiGraph,
    layers: list,
) -> tuple[list[int], float]:
    """Find the minimum-cost route through the layered photonic DAG.

    The routing graph carries all photonic semantics in its edge weights
    (``-log`` fidelities set during :func:`graph.construct_photon_graph`), so
    finding the route is a plain shortest-path problem. Edge weights are ``>= 0`` but
    include ``-log(1.0) == -0.0``, which Dijkstra's non-negativity check rejects,
    so Bellman-Ford is used.

    Args:
        graph: Weighted directed acyclic graph as produced by
            :func:`graph.construct_photon_graph`.
        layers: Per-layer node index arrays as returned by
            :func:`graph.construct_photon_graph`.

    Returns:
        A tuple ``(relative_path_indices, final_cost)`` where
        *relative_path_indices* is the list of within-layer positions of each
        chosen node and *final_cost* is the total accumulated path cost. Returns
        ``([], inf)`` if the sink is unreachable from the source.
    """
    source_node = layers[0][0]
    sink_node = layers[-1][0]

    paths = rx.digraph_bellman_ford_shortest_paths(graph, source_node, target=sink_node, weight_fn=float)
    if sink_node not in paths:
        return [], float("inf")

    absolute_path_nodes = list(paths[sink_node])
    cost = sum(itertools.starmap(graph.get_edge_data, itertools.pairwise(absolute_path_nodes)))
    if not math.isfinite(cost):
        return [], math.inf

    relative_path_indices = [
        list(layers[layer_idx]).index(node_id) for layer_idx, node_id in enumerate(absolute_path_nodes)
    ]

    return relative_path_indices, cost


def _log(value: float) -> float:
    """Return ``log(value)``, with ``-inf`` for zero."""
    return math.log(value) if value > 0 else -math.inf


def _transmission_key(transmission: float, log_transmission: float) -> tuple[float, float]:
    """Return a sort key that ranks by transmission, and by its logarithm only after underflow.

    Comparing the transmissions keeps exact ties. Only a transmission that
    underflows to zero needs its logarithm to stay comparable.
    """
    return transmission, log_transmission if transmission == 0 else 0.0


def select_output_window(output_transmission: list[float], target_dim: int) -> int:
    """Select the contiguous output window with the highest transmission product.

    Products that underflow to zero are compared by the sums of the
    logarithms of their transmissions.

    Args:
        output_transmission: Per-mode output transmission probabilities.
        target_dim: Width of the computation zone.

    Returns:
        Upper mode of the window. Ties select the upper window.

    Raises:
        ValueError: If every window has zero transmission.
    """

    def key(start: int) -> tuple[float, float]:
        window = output_transmission[start : start + target_dim]
        return _transmission_key(math.prod(window), math.fsum(map(_log, window)))

    best = max(range(len(output_transmission) - target_dim + 1), key=key)
    if key(best)[1] == -math.inf:
        msg = "No route with nonzero transmission reaches an output window."
        raise ValueError(msg)
    return best


def _zone_distance(mode: int, zone_start: int, target_dim: int) -> int:
    """Return the number of modes between a mode and the nearest computation-zone mode."""
    return max(zone_start - mode, mode - (zone_start + target_dim - 1), 0)


def input_port_score(transmission: float, mode: int, zone_start: int, target_dim: int, cross_weight: float) -> float:
    """Score an input port by its transmission and its distance to the computation zone.

    A photon needs one cross per mode between its input port and the nearest
    zone mode. The score ``t * w**h`` multiplies the input transmission ``t``
    by the cross transmission ``w`` once for each of these ``h`` modes.

    Args:
        transmission: Input transmission probability of the port.
        mode: Spatial mode of the port.
        zone_start: Upper mode of the computation zone.
        target_dim: Width of the computation zone.
        cross_weight: Expected transmission of one cross.

    Returns:
        Expected transmission of the port up to the computation zone.
    """
    return transmission * cross_weight ** _zone_distance(mode, zone_start, target_dim)


def select_input_ports(
    input_transmission: list[float],
    num_photons: int,
    zone_start: int,
    target_dim: int,
    cross_weight: float,
) -> list[int]:
    """Select one input port per photon by :func:`input_port_score`.

    Two photons in the same first-layer MZI would share that MZI. Each
    first-layer MZI therefore offers only its higher-scoring mode, and the
    photons use the MZIs with the highest scores. Scores that underflow to
    zero are compared by their logarithms.

    Args:
        input_transmission: Per-mode input transmission probabilities.
        num_photons: Number of photons.
        zone_start: Upper mode of the computation zone.
        target_dim: Width of the computation zone.
        cross_weight: Expected transmission of one cross.

    Returns:
        Input ports in ascending mode order.

    Raises:
        ValueError: If fewer than ``num_photons`` first-layer MZIs have a port
            with nonzero transmission.
    """

    def key(mode: int) -> tuple[float, float]:
        transmission = input_transmission[mode]
        distance = _zone_distance(mode, zone_start, target_dim)
        log_score = _log(transmission) + (distance * _log(cross_weight) if distance else 0.0)
        return _transmission_key(input_port_score(transmission, mode, zone_start, target_dim, cross_weight), log_score)

    candidates = [max((top, top + 1), key=key) for top in mzi_top_modes(len(input_transmission), 0)]
    ports = heapq.nlargest(num_photons, candidates, key=key)
    if key(ports[-1])[1] == -math.inf:
        msg = "No route with nonzero transmission reaches an output window."
        raise ValueError(msg)
    return sorted(ports)


@dataclass
class PhotonRouting:
    """MZI-disjoint routes of all photons to the computation zone.

    Attributes:
        routes: One route per photon, ordered from the upper photon to the
            lower photon. Each route lists the mode of the photon at every
            layer boundary of the routing region, from the input port to the
            zone mode where the photon enters the computation zone.
        zone_start: Upper mode of the computation zone.
    """

    routes: list[list[int]]
    zone_start: int


@dataclass(frozen=True)
class _RoutingProblem:
    """Chip, ports, and costs shared by all routing passes of one compilation."""

    chip_dim: int
    target_dim: int
    input_ports: list[int]
    bar: list[float]
    cross: list[float]
    lateness_weight: float

    def graph(self, photon: int, exit_modes: list[int], blocked: set[tuple[int, int]]) -> RoutingGraph:
        """Return the routing DAG of one photon."""
        return construct_photon_graph(
            self.chip_dim,
            self.target_dim,
            self.input_ports[photon],
            exit_modes,
            blocked,
            self.bar,
            self.cross,
            self.lateness_weight,
        )

    def mzis(self, route: list[int]) -> set[tuple[int, int]]:
        """Return ``(layer, upper mode)`` of every MZI that a route passes."""
        entries = ((layer, mzi_top_mode(self.chip_dim, layer, mode)) for layer, mode in enumerate(route[:-1]))
        return {(layer, top) for layer, top in entries if top is not None}


def _lowest_route(routing_graph: RoutingGraph) -> list[int]:
    """Return the route that stays on the highest mode indices.

    The route takes the highest mode at each layer boundary from which the
    sink stays reachable.

    Args:
        routing_graph: Routing DAG of one photon.

    Returns:
        Mode of the route at every layer boundary, or ``[]`` if the sink is
        unreachable.
    """
    graph, layers = routing_graph.graph, routing_graph.layers
    node, sink = layers[0][0], layers[-1][0]
    reaches_sink = rx.ancestors(graph, sink) | {sink}
    if node not in reaches_sink:
        return []

    route = []
    for layer in layers[1:-1]:
        successors = reaches_sink.intersection(graph.successor_indices(node))
        mode = max(mode for mode, candidate in enumerate(layer) if candidate in successors)
        route.append(mode)
        node = layer[mode]
    return route


def _route_in_order(
    problem: _RoutingProblem,
    first_exit_modes: list[int],
    corridors: list[set[tuple[int, int]]] | None = None,
) -> tuple[list[list[int]], float] | None:
    """Route the photons on shortest paths, from the upper photon to the lower photon.

    Each photon avoids the MZIs of the earlier photons. The upper photon may
    exit on any of ``first_exit_modes``. Photon ``k`` exits ``2 * k`` modes
    below the exit of the upper photon.

    Args:
        problem: Chip, ports, and costs.
        first_exit_modes: Modes on which the upper photon may exit.
        corridors: MZIs that each photon keeps free for the lower photons.

    Returns:
        The routes and their total cost, or ``None`` if a photon has no route.
    """
    blocked: set[tuple[int, int]] = set()
    routes: list[list[int]] = []
    total_cost = 0.0
    for photon in range(len(problem.input_ports)):
        exit_modes = first_exit_modes if photon == 0 else [routes[0][-1] + 2 * photon]
        keep_free = corridors[photon] if corridors is not None else set()
        routing_graph = problem.graph(photon, exit_modes, blocked | keep_free)
        route, cost = get_best_route(routing_graph.graph, routing_graph.layers)
        if not route:
            return None
        routes.append(route[1:-1])
        total_cost += cost
        blocked |= problem.mzis(routes[-1])
    return routes, total_cost


def _lower_corridors(problem: _RoutingProblem, first_exit: int) -> list[set[tuple[int, int]]] | None:
    """Return for each photon the MZIs that the lower photons need at least.

    The photons are routed from the lower photon to the upper photon, each on
    its lowest feasible route. A photon cannot pass another photon without
    sharing an MZI. A photon that avoids the lowest route of the next photon
    therefore leaves as much room as possible for the lower photons, as long
    as every MZI has a bar and a cross step. An MZI without one of these steps
    can make a lowest route block an upper photon that other routes leave
    free, see :func:`_route_jointly`.

    Args:
        problem: Chip, ports, and costs.
        first_exit: Exit mode of the upper photon.

    Returns:
        For each photon, the MZIs of the lowest route of the next photon, or
        ``None`` if a photon has no route next to the lowest route below it.
    """
    corridors: list[set[tuple[int, int]]] = [set() for _ in problem.input_ports]
    below: set[tuple[int, int]] = set()
    for photon in reversed(range(len(problem.input_ports))):
        corridors[photon] = below
        route = _lowest_route(problem.graph(photon, [first_exit + 2 * photon], below))
        if not route:
            return None
        below = problem.mzis(route)
    return corridors


def _route_jointly(problem: _RoutingProblem, first_exit: int) -> tuple[list[list[int]], float] | None:
    """Route all photons together on the MZI-disjoint routes with the lowest total cost.

    A state holds the mode of every photon at one layer boundary, from the
    upper photon to the lower photon. Two photons cannot swap their order
    without sharing an MZI, so the modes of a state ascend, and only
    neighboring photons can meet in an MZI. A state is valid if no two
    neighboring photons enter the same MZI of the next layer. Each photon moves along the edges
    of its own routing DAG, so the search finds MZI-disjoint routes whenever
    such routes exist.

    The search is an A* search over the states. Its estimate of the remaining
    cost is the sum of the shortest remaining costs of the single photons, so
    the first final state it reaches has the lowest total cost. It skips
    states in which two neighboring photons cannot both reach their exits.
    The number of visited states can still grow exponentially with the
    number of photons.

    Args:
        problem: Chip, ports, and costs.
        first_exit: Exit mode of the upper photon. Photon ``k`` exits ``2 * k``
            modes below.

    Returns:
        The routes and their total cost, or ``None`` if no MZI-disjoint routes
        exist.
    """
    routing_layers = problem.chip_dim - problem.target_dim
    num_photons = len(problem.input_ports)
    exits = [first_exit + 2 * photon for photon in range(num_photons)]
    graphs = [problem.graph(photon, [exits[photon]], set()) for photon in range(num_photons)]

    def moves(photon: int, layer: int, mode: int) -> list[tuple[int, float]]:
        graph, node = graphs[photon].graph, graphs[photon].layers[layer + 1][mode]
        return [(graph[target], cost) for _, target, cost in graph.out_edges(node) if graph[target] != "sink"]

    def separated(boundary: int, upper: int, lower: int) -> bool:
        if boundary == routing_layers:
            return True
        top = mzi_top_mode(problem.chip_dim, boundary, upper)
        return top is None or top != mzi_top_mode(problem.chip_dim, boundary, lower)

    # Shortest remaining cost of each photon from each mode at each boundary.
    remaining = [[dict.fromkeys(range(problem.chip_dim), math.inf) for _ in range(routing_layers + 1)] for _ in exits]
    for photon, exit_mode in enumerate(exits):
        remaining[photon][routing_layers][exit_mode] = 0.0
        for layer in reversed(range(routing_layers)):
            for mode in range(problem.chip_dim):
                remaining[photon][layer][mode] = min(
                    (cost + remaining[photon][layer + 1][successor] for successor, cost in moves(photon, layer, mode)),
                    default=math.inf,
                )
    if any(remaining[photon][0][mode] == math.inf for photon, mode in enumerate(problem.input_ports)):
        return None
    # Mode pairs from which two neighboring photons can both reach their exits.
    pair_alive: list[list[set[tuple[int, int]]]] = []
    for upper in range(num_photons - 1):
        alive = [set() for _ in range(routing_layers + 1)]
        alive[routing_layers] = {(exits[upper], exits[upper + 1])}
        for layer in reversed(range(routing_layers)):
            for a, b in itertools.combinations(range(problem.chip_dim), 2):
                if separated(layer, a, b) and any(
                    (next_a, next_b) in alive[layer + 1]
                    for next_a, _ in moves(upper, layer, a)
                    for next_b, _ in moves(upper + 1, layer, b)
                ):
                    alive[layer].add((a, b))
        pair_alive.append(alive)

    def estimate(layer: int, state: tuple[int, ...]) -> float:
        if any(state[photon : photon + 2] not in pair_alive[photon][layer] for photon in range(num_photons - 1)):
            return math.inf
        return math.fsum(remaining[photon][layer][mode] for photon, mode in enumerate(state))

    start = tuple(problem.input_ports)
    previous: dict[tuple[int, tuple[int, ...]], tuple[int, tuple[int, ...]] | None] = {(0, start): None}
    best_cost = {(0, start): 0.0}
    queue = [(estimate(0, start), 0.0, 0, start)]
    while queue:
        _, cost, layer, state = heapq.heappop(queue)
        if cost > best_cost[layer, state] or not math.isfinite(cost + estimate(layer, state)):
            continue
        if layer == routing_layers:
            key: tuple[int, tuple[int, ...]] | None = (layer, state)
            states = []
            while key is not None:
                states.append(key[1])
                key = previous[key]
            return [list(route) for route in zip(*reversed(states), strict=True)], cost
        # Extend the successor photon by photon and drop partial states early.
        partial: list[tuple[tuple[int, ...], float]] = [((), cost)]
        for photon, mode in enumerate(state):
            partial = [
                ((*modes, successor), partial_cost + step_cost)
                for modes, partial_cost in partial
                for successor, step_cost in moves(photon, layer, mode)
                if not modes or separated(layer + 1, modes[-1], successor)
            ]
        for successor_state, successor_cost in partial:
            key = (layer + 1, successor_state)
            if successor_cost < best_cost.get(key, math.inf):
                successor_estimate = estimate(layer + 1, successor_state)
                if math.isfinite(successor_estimate):
                    best_cost[key] = successor_cost
                    previous[key] = (layer, state)
                    heapq.heappush(
                        queue, (successor_cost + successor_estimate, successor_cost, layer + 1, successor_state)
                    )
    return None


def route_photons(
    chip_dim: int,
    target_dim: int,
    input_transmission: list[float],
    output_transmission: list[float],
    beam_splitter_reflectivities: list[float],
    cross_weight: float | None = None,
    lateness_weight: float = 0.0,
) -> PhotonRouting:
    """Route each photon to the computation zone without shared MZIs.

    The output window with the highest transmission defines the computation
    zone. :func:`select_input_ports` selects one input port per photon. The
    photons are then routed one at a time, from the upper photon to the lower
    photon. Each route is a shortest path through a graph that excludes the
    MZIs of the earlier routes. The upper photon may enter the zone on its
    first or second mode, and this choice fixes every other second zone mode
    as the entry of the next photon.

    An earlier route can block every route of a later photon. Only then, each
    photon also keeps free the lowest feasible route of the next photon, see
    :func:`_lower_corridors`. This second pass tries both entry modes of the
    upper photon and keeps the routes with the lower total cost. The first
    pass does not reserve corridors because a corridor can force a photon
    onto a costlier route.

    An MZI without a bar or a cross step can make the lowest routes block a
    photon although MZI-disjoint routes exist. Only if the second pass fails
    for both entry modes, :func:`_route_jointly` searches the modes of all
    photons together. This last pass is exact, but its run time can grow
    exponentially with the number of photons.

    Args:
        chip_dim: Total number of spatial modes on the chip.
        target_dim: Width of the computation zone.
        input_transmission: Per-mode input transmission probabilities.
        output_transmission: Per-mode output transmission probabilities.
        beam_splitter_reflectivities: Flat in/out reflectivity pairs in layer
            and MZI order.
        cross_weight: Expected transmission of one cross for the input port
            selection. ``None`` uses the mean cross fidelity of the chip.
        lateness_weight: Extra cost of a cross per remaining routing layer, see
            :func:`graph.construct_photon_graph`.

    Returns:
        The routes and the upper mode of the computation zone.

    Raises:
        ValueError: If no MZI-disjoint routes with nonzero transmission connect
            the input ports to the computation zone.
    """
    bar, cross = determine_routing_fidelities(beam_splitter_reflectivities, chip_dim)
    if cross_weight is None:
        cross_weight = statistics.fmean(cross)
    zone_start = select_output_window(output_transmission, target_dim)
    input_ports = select_input_ports(input_transmission, target_dim // 2, zone_start, target_dim, cross_weight)
    problem = _RoutingProblem(chip_dim, target_dim, input_ports, bar, cross, lateness_weight)

    result = _route_in_order(problem, [zone_start, zone_start + 1])
    if result is None:
        candidates = []
        for first_exit in (zone_start, zone_start + 1):
            corridors = _lower_corridors(problem, first_exit)
            if corridors is not None and (candidate := _route_in_order(problem, [first_exit], corridors)):
                candidates.append(candidate)
        if not candidates:
            candidates = [
                candidate
                for first_exit in (zone_start, zone_start + 1)
                if (candidate := _route_jointly(problem, first_exit)) is not None
            ]
        if not candidates:
            msg = "No MZI-disjoint routes with nonzero transmission connect the input ports to the computation zone."
            raise ValueError(msg)
        result = min(candidates, key=operator.itemgetter(1))

    return PhotonRouting(routes=result[0], zone_start=zone_start)


def infer_input_and_output_ports(routing: PhotonRouting, target_dim: int) -> tuple[list[int], list[int]]:
    """Infer the physical input modes and the output window from photon routes.

    Args:
        routing: Photon routes as returned by :func:`route_photons`.
        target_dim: Width of the computation zone.

    Returns:
        Input mode of each photon and the modes of the computation zone.
    """
    input_ports = [route[0] for route in routing.routes]
    return input_ports, list(range(routing.zone_start, routing.zone_start + target_dim))


def route_to_movement_mask(
    routing: PhotonRouting,
    chip_dim: int,
    target_dim: int,
) -> torch.Tensor:
    """Convert photon routes to a movement mask for the phase optimizer.

    The mask encodes the state of each (mode, layer) cell on the chip using
    :class:`MaskState` values. An MZI that a photon crosses is ``CROSS``. Every
    other MZI of the routing region is ``BAR``. The computation zone is
    ``MZI``, and MZIs on its upper and lower edges act as virtual phase
    shifters.

    Args:
        routing: Photon routes as returned by :func:`route_photons`.
        chip_dim: Total number of spatial modes on the chip.
        target_dim: Width of the computation zone.

    Returns:
        Integer tensor of shape ``(chip_dim, chip_dim)`` containing
        :class:`MaskState` codes for every (mode, layer) position.

    Raises:
        ValueError: If a route step is neither straight through nor a cross of
            an MZI.
    """
    movement_mask = torch.ones((chip_dim, chip_dim), dtype=torch.int)
    zone_start = routing.zone_start

    for route in routing.routes:
        for layer in range(chip_dim - target_dim):
            mode, next_mode = route[layer], route[layer + 1]
            if mode == next_mode:
                continue
            top = mzi_top_mode(chip_dim, layer, mode)
            if top is None or {mode, next_mode} != {top, top + 1}:
                msg = (
                    f"Invalid step from mode {mode} to mode {next_mode} at chip layer {layer}: a routing step "
                    f"must be straight through (bar) or cross an MZI pair."
                )
                raise ValueError(msg)
            movement_mask[top : top + 2, layer] = MaskState.CROSS

    compute_layer_start = chip_dim - target_dim
    movement_mask[zone_start : zone_start + target_dim, compute_layer_start:] = MaskState.MZI

    # Convert mixed compute-boundary pairs to virtual phase-shifter states.
    for chip_layer in range(compute_layer_start, chip_dim):
        for top in mzi_top_modes(chip_dim, chip_layer):
            bot = top + 1
            top_is_compute = movement_mask[top, chip_layer].item() == MaskState.MZI
            bot_is_compute = movement_mask[bot, chip_layer].item() == MaskState.MZI

            if top_is_compute and not bot_is_compute:
                movement_mask[top, chip_layer] = MaskState.TOP_ONLY
                movement_mask[bot, chip_layer] = MaskState.TOP_ONLY
            elif bot_is_compute and not top_is_compute:
                movement_mask[top, chip_layer] = MaskState.BOT_ONLY
                movement_mask[bot, chip_layer] = MaskState.BOT_ONLY

    return movement_mask
