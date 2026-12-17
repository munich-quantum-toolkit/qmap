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
from functools import cache

import torch

from .graph import RoutingGraph, construct_routing_graph, determine_routing_fidelities
from .mesh import mzi_top_mode, mzi_top_modes

DEFAULT_LATENESS_WEIGHT = 0.001
DEFAULT_SEARCH_LIMIT = 100_000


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


def rank_output_windows(output_transmission: list[float], target_dim: int) -> list[int]:
    """Rank transmitting windows by product, preferring the upper window on ties."""
    scores = {}
    for start in range(len(output_transmission) - target_dim + 1):
        window = output_transmission[start : start + target_dim]
        if all(window):
            product = math.prod(window)
            scores[start] = (product, 0.0 if product else math.fsum(map(math.log, window)))
    if not scores:
        msg = "No route with nonzero transmission reaches an output window."
        raise ValueError(msg)
    return sorted(scores, key=scores.__getitem__, reverse=True)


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
        score = input_port_score(transmission, mode, zone_start, target_dim, cross_weight)
        if score or not transmission:
            return score, 0.0 if score else -math.inf
        # Compare underflowed scores in log space.
        distance = _zone_distance(mode, zone_start, target_dim)
        return score, math.log(transmission) + distance * math.log(cross_weight)

    candidates = [max((top, top + 1), key=key) for top in mzi_top_modes(len(input_transmission), 0)]
    ports = heapq.nlargest(num_photons, candidates, key=key)
    if not input_transmission[ports[-1]]:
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

    @property
    def input_ports(self) -> list[int]:
        """The input mode of each photon in route order."""
        return [route[0] for route in self.routes]

    @property
    def output_ports(self) -> list[int]:
        """The two output modes per photon in the computation zone."""
        return list(range(self.zone_start, self.zone_start + 2 * len(self.routes)))


@dataclass(frozen=True)
class _RoutingProblem:
    """Chip, ports, and costs shared by all routing passes of one compilation."""

    chip_dim: int
    input_ports: list[int]
    graph: RoutingGraph

    def mzis(self, route: list[int]) -> set[tuple[int, int]]:
        """Return ``(layer, upper mode)`` of every MZI that a route passes."""
        entries = ((layer, mzi_top_mode(self.chip_dim, layer, mode)) for layer, mode in enumerate(route[:-1]))
        return {(layer, top) for layer, top in entries if top is not None}


@dataclass
class _SearchBudget:
    """Search states that the exact passes may still expand in one routing call."""

    limit: int
    expanded: int = 0

    def expand(self) -> None:
        """Count one expanded state and stop the search once the limit is reached.

        Raises:
            ValueError: If the search has already expanded ``limit`` states.
        """
        if self.expanded == self.limit:
            msg = (
                f"The exact routing search stopped after search_limit={self.limit} states. MZI-disjoint routes "
                f"may still exist. Increase routing_search_limit to search further."
            )
            raise ValueError(msg)
        self.expanded += 1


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
        route, cost = problem.graph.route(problem.input_ports[photon], exit_modes, blocked | keep_free)
        if not route:
            return None
        routes.append(route)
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
        route, _ = problem.graph.route(problem.input_ports[photon], [first_exit + 2 * photon], below, lowest=True)
        if not route:
            return None
        below = problem.mzis(route)
    return corridors


def _route_jointly(
    problem: _RoutingProblem,
    first_exit: int,
    budget: _SearchBudget,
    input_costs: dict[int, float] | None = None,
) -> tuple[list[list[int]], float] | None:
    """Find minimum-cost disjoint routes by resolving one shared MZI at a time.

    At least one of the two photons must avoid the shared MZI. Try both
    restrictions and reroute only the affected photon. The sum of the
    individual shortest paths bounds the cost of any solution under those
    restrictions, so the first conflict-free solution has minimum cost.
    The search can take exponential time, so every expanded state counts
    toward the budget of the routing call.
    """

    @cache
    def shortest(photon: int, blocked: frozenset[tuple[int, int]]) -> tuple[list[int], float, set[tuple[int, int]]]:
        inputs = problem.input_ports[photon] if input_costs is None else input_costs
        route, cost = problem.graph.route(inputs, [first_exit + 2 * photon], blocked)
        return route, cost, problem.mzis(route)

    blocked: tuple[frozenset[tuple[int, int]], ...] = (frozenset(),) * len(problem.input_ports)
    paths = []
    for photon, restrictions in enumerate(blocked):
        path = shortest(photon, restrictions)
        if not path[0]:
            return None
        paths.append(path)

    seen = {blocked}
    # Break ties in favor of the newest branch to avoid expanding an entire level of equal-cost paths.
    order = itertools.count(step=-1)
    queue = [(math.fsum(cost for _, cost, _ in paths), next(order), blocked, paths)]
    while queue:
        budget.expand()
        cost, _, blocked, paths = heapq.heappop(queue)
        # Neighbors must meet before two nonadjacent routes can cross.
        # Resolve the conflict with the largest unavoidable cost increase first.
        branches = []
        best_increase = -math.inf
        for lower in range(1, len(paths)):
            shared = paths[lower - 1][2] & paths[lower][2]
            if not shared:
                continue
            conflict = min(shared)
            alternatives = []
            for photon in (lower - 1, lower):
                restrictions = blocked[photon] | {conflict}
                path = shortest(photon, restrictions)
                alternatives.append((photon, restrictions, path))
            increase = min(path[1] - paths[i][1] for i, _, path in alternatives)
            if increase > best_increase:
                best_increase = increase
                branches = alternatives
                if increase == math.inf:
                    break
        if not branches:
            return [route for route, _, _ in paths], cost
        for photon, restrictions, path in branches:
            child = (*blocked[:photon], restrictions, *blocked[photon + 1 :])
            if not path[0] or child in seen:
                continue
            seen.add(child)
            updated = paths.copy()
            updated[photon] = path
            heapq.heappush(queue, (math.fsum(c for _, c, _ in updated), next(order), child, updated))
    return None


def route_photons(
    target_dim: int,
    input_transmission: list[float],
    output_transmission: list[float],
    beam_splitter_reflectivities: list[float],
    cross_weight: float | None = None,
    lateness_weight: float = DEFAULT_LATENESS_WEIGHT,
    search_limit: int = DEFAULT_SEARCH_LIMIT,
) -> PhotonRouting:
    """Route each photon to the computation zone without shared MZIs.

    Start with the best input ports for the highest-transmission window.
    Route each photon in turn, skipping MZIs used by earlier photons. The
    first photon enters on one of the first two modes of the window. Each
    subsequent photon enters two modes below its predecessor.

    If a route blocks another photon, reserve corridors for lower photons
    and retry both entry modes. Missing bar or cross steps can still block
    these corridors. In that case, resolve conflicts between shortest paths
    with an exact search that can take exponential time. ``search_limit``
    bounds the number of states that this search expands in total.

    If the selected ports fail, allow all transmitting inputs and include
    their losses in the search before trying the next window.

    Args:
        target_dim: Width of the computation zone.
        input_transmission: Per-mode input transmission probabilities.
        output_transmission: Per-mode output transmission probabilities.
        beam_splitter_reflectivities: Flat in/out reflectivity pairs in layer
            and MZI order.
        cross_weight: Expected transmission of one cross for the input port
            selection. ``None`` uses the mean cross fidelity of the chip.
        lateness_weight: Extra cost of a cross per remaining routing layer, see
            :func:`graph.construct_routing_graph`.
        search_limit: Maximum number of states that the exact search expands
            over all its calls before it gives up.

    Returns:
        The routes and the upper mode of the computation zone.

    Raises:
        ValueError: If the dimensions, calibration data, routing weights or
            search limit are invalid, if no disjoint routes with nonzero
            transmission exist, or if the exact search reaches
            ``search_limit`` before it finds routes.
    """
    chip_dim = len(input_transmission)
    if chip_dim == 0 or chip_dim % 2:
        msg = f"input_transmissions length (chip_dim) must be a positive even number, got {chip_dim}."
        raise ValueError(msg)
    if target_dim <= 0 or target_dim % 2:
        msg = f"target dimension must be a positive even number, got {target_dim}."
        raise ValueError(msg)
    if target_dim >= chip_dim:
        msg = f"target dimension {target_dim} must be smaller than chip dimension {chip_dim}."
        raise ValueError(msg)

    for name, values, count in (
        ("input_transmissions", input_transmission, chip_dim),
        ("output_transmissions", output_transmission, chip_dim),
        ("beam_splitter_reflectivities", beam_splitter_reflectivities, chip_dim * (chip_dim - 1)),
    ):
        if len(values) != count:
            msg = f"{name} must have length {count}, got {len(values)}."
            raise ValueError(msg)
        for value in values:
            if not 0.0 <= value <= 1.0:
                msg = f"{name} values must be finite and in [0, 1], got {value}."
                raise ValueError(msg)

    if cross_weight is not None and not 0.0 < cross_weight <= 1.0:
        msg = f"routing_cross_weight must be in (0, 1], got {cross_weight}."
        raise ValueError(msg)
    if not math.isfinite(lateness_weight) or lateness_weight < 0.0:
        msg = f"routing_lateness_weight must be finite and nonnegative, got {lateness_weight}."
        raise ValueError(msg)
    # The sum of all lateness factors is at most chip_dim ** 3.
    if not math.isfinite(lateness_weight * chip_dim**3):
        msg = f"routing_lateness_weight={lateness_weight} is too large for chip_dim={chip_dim}."
        raise ValueError(msg)
    if search_limit < 1:
        msg = f"routing_search_limit must be positive, got {search_limit}."
        raise ValueError(msg)

    bar, cross = determine_routing_fidelities(beam_splitter_reflectivities, chip_dim)
    if cross_weight is None:
        # Without crosses, the route itself restricts the choice to ports inside the window.
        cross_weight = statistics.fmean(cross) or 1.0
    windows = rank_output_windows(output_transmission, target_dim)
    ports = select_input_ports(input_transmission, target_dim // 2, windows[0], target_dim, cross_weight)
    graph = construct_routing_graph(chip_dim, target_dim, bar, cross, lateness_weight)
    problem = _RoutingProblem(chip_dim, ports, graph)
    exits = [windows[0], windows[0] + 1]
    result = _route_in_order(problem, exits)
    if result is not None:
        return PhotonRouting(result[0], windows[0])

    candidates = []
    for first_exit in exits:
        corridors = _lower_corridors(problem, first_exit)
        if corridors is not None and (candidate := _route_in_order(problem, [first_exit], corridors)):
            candidates.append(candidate)
    budget = _SearchBudget(search_limit)
    if not candidates:
        candidates = [route for mode in exits if (route := _route_jointly(problem, mode, budget)) is not None]
    if candidates:
        return PhotonRouting(min(candidates, key=operator.itemgetter(1))[0], windows[0])

    # The shortest path already accounts for each cross, so only charge the actual input loss here.
    input_costs = {mode: -math.log(t) for mode, t in enumerate(input_transmission) if t}
    for start in windows:
        if start == windows[0] and len(input_costs) == len(ports):
            continue
        candidates = [
            route
            for mode in (start, start + 1)
            if (route := _route_jointly(problem, mode, budget, input_costs)) is not None
        ]
        if candidates:
            return PhotonRouting(min(candidates, key=operator.itemgetter(1))[0], start)
    msg = "No MZI-disjoint routes with nonzero transmission connect the input ports to the computation zone."
    raise ValueError(msg)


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
