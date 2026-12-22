# Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
# Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
# All rights reserved.
#
# SPDX-License-Identifier: MIT
#
# Licensed under the MIT License

"""Routing graphs and fidelity scoring for the photonic compiler."""

from __future__ import annotations

import math
from dataclasses import dataclass
from typing import TYPE_CHECKING

from .mesh import mzi_top_modes

if TYPE_CHECKING:
    from collections.abc import Sequence
    from collections.abc import Set as AbstractSet


def bar_fidelity(r: Sequence[float]) -> float:
    """Compute the straight-through probability of an MZI with bar phases.

    Args:
        r: Input and output beam-splitter reflectivities.

    Returns:
        Probability of remaining in the input mode.
    """
    return (math.sqrt(r[0] * r[1]) + math.sqrt((1 - r[0]) * (1 - r[1]))) ** 2


def cross_fidelity(r: Sequence[float]) -> float:
    """Compute the swap probability of an MZI with cross phases.

    Args:
        r: Input and output beam-splitter reflectivities.

    Returns:
        Probability of moving to the paired mode.
    """
    return (math.sqrt((1 - r[0]) * r[1]) + math.sqrt(r[0] * (1 - r[1]))) ** 2


def determine_routing_fidelities(
    beam_splitter_reflectivities: list[float],
    chip_dim: int,
) -> tuple[list[float], list[float]]:
    """Compute bar and cross fidelities in layer and MZI order.

    Args:
        beam_splitter_reflectivities: Flat in/out reflectivity pairs.
        chip_dim: Number of spatial modes and layers.

    Returns:
        Bar and cross fidelities for every MZI.
    """
    count = sum(len(mzi_top_modes(chip_dim, layer)) for layer in range(chip_dim))
    pairs = [beam_splitter_reflectivities[2 * i : 2 * i + 2] for i in range(count)]
    return [bar_fidelity(pair) for pair in pairs], [cross_fidelity(pair) for pair in pairs]


def _loss_cost(fidelity: float) -> float:
    """Clamp roundoff above one and exclude steps with zero probability."""
    return -math.log(min(fidelity, 1.0)) if fidelity > 0 else math.inf


@dataclass
class RoutingGraph:
    """Weighted transitions indexed by routing layer and input mode."""

    layers: list[list[list[tuple[int, float]]]]

    def route(
        self,
        inputs: int | dict[int, float],
        exits: list[int],
        blocked: AbstractSet[tuple[int, int]],
        *,
        lowest: bool = False,
    ) -> tuple[list[int], float]:
        """Find a shortest route, or the lowest feasible route to reserve a corridor.

        The input is either a fixed port or a map of ports to input losses.
        Work backwards from the exits. Each mode only needs the cost of its
        successors in the next layer. For a corridor, prefer the larger mode
        at each boundary as long as it can still reach an exit.
        """
        width = len(self.layers[0])
        costs = [math.inf] * width
        for mode in exits:
            costs[mode] = 0.0
        steps = []
        for layer in reversed(range(len(self.layers))):
            previous = [math.inf] * width
            successors = [-1] * width
            for mode, edges in enumerate(self.layers[layer]):
                for dest, weight in edges:
                    cost = weight + costs[dest]
                    if cost == math.inf:
                        continue
                    prefer = dest > successors[mode] if lowest else cost < previous[mode]
                    if prefer:
                        previous[mode] = cost
                        successors[mode] = dest
            for top in mzi_top_modes(width, layer):
                if (layer, top) in blocked:
                    previous[top] = previous[top + 1] = math.inf
            steps.append(successors)
            costs = previous

        if isinstance(inputs, int):
            port = inputs
        else:
            port = min(inputs, key=lambda mode: costs[mode] + inputs[mode])
            costs[port] += inputs[port]
        if costs[port] == math.inf:
            return [], math.inf
        route = [port]
        for successors in reversed(steps):
            route.append(successors[route[-1]])
        return route, costs[port]


def construct_routing_graph(
    chip_dim: int, target_dim: int, bar: list[float], cross: list[float], lateness_weight: float = 0.0
) -> RoutingGraph:
    """Build the weighted mesh once for all photons, including uncoupled edge modes."""
    layers = []
    index = 0
    for layer in range(chip_dim - target_dim):
        edges = [[(mode, 0.0)] for mode in range(chip_dim)]
        lateness = lateness_weight * (chip_dim - target_dim - 1 - layer)
        for top in mzi_top_modes(chip_dim, layer):
            straight = _loss_cost(bar[index])
            swap = _loss_cost(cross[index]) + lateness
            for mode, partner in ((top, top + 1), (top + 1, top)):
                edges[mode] = [(dest, cost) for dest, cost in ((mode, straight), (partner, swap)) if cost < math.inf]
            index += 1
        layers.append(edges)
    return RoutingGraph(layers)
