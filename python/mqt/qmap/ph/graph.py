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

import rustworkx as rx

from .mesh import mzi_top_mode, mzi_top_modes

if TYPE_CHECKING:
    from collections.abc import Iterable, Sequence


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


def _loss_cost(fidelities: Iterable[float]) -> float:
    """Sum negative log probabilities, with infinite cost for a blocked path.

    Summing logs avoids underflow in products of small probabilities. Clamping
    to one removes roundoff above one from the MZI fidelity calculation.
    """
    return sum(-math.log(min(value, 1.0)) if value > 0 else math.inf for value in fidelities)


@dataclass
class RoutingGraph:
    """Routing DAG of one photon and its per-layer node indices.

    ``layers`` holds the source, one node per mode for each layer boundary of
    the routing region, and the sink.
    """

    graph: rx.PyDiGraph
    layers: list[list[int]]


def _mzi_offsets(chip_dim: int) -> list[int]:
    """Return the index of the first MZI of each layer in layer and MZI order."""
    offsets = [0]
    for layer in range(chip_dim - 1):
        offsets.append(offsets[-1] + len(mzi_top_modes(chip_dim, layer)))
    return offsets


def construct_photon_graph(
    chip_dim: int,
    target_dim: int,
    input_port: int,
    exit_modes: list[int],
    blocked_mzis: set[tuple[int, int]],
    bar_fidelities: list[float],
    cross_fidelities: list[float],
    lateness_weight: float = 0.0,
) -> RoutingGraph:
    """Construct the routing DAG of one photon through the routing region.

    The source connects to the input port. Each MZI adds a bar edge and a cross
    edge with weight ``-log`` of its fidelity. A step with zero fidelity has no
    edge. An uncoupled edge mode passes without loss. Blocked MZIs have no
    edges, so the photon cannot share an MZI with an earlier photon. The exit
    modes connect to the sink.

    Args:
        chip_dim: Total number of spatial modes on the chip.
        target_dim: Width of the computation zone.
        input_port: Spatial mode where the photon enters.
        exit_modes: Computation-zone modes the photon may reach.
        blocked_mzis: ``(layer, upper mode)`` of MZIs used by earlier photons.
        bar_fidelities: Bar probabilities in layer and MZI order.
        cross_fidelities: Cross probabilities in layer and MZI order.
        lateness_weight: Extra cost of a cross per remaining routing layer. A
            positive value moves crosses toward the computation zone.

    Returns:
        Weighted directed acyclic graph and its layer indices.
    """
    routing_layers = chip_dim - target_dim
    offsets = _mzi_offsets(chip_dim)
    graph = rx.PyDiGraph()
    layers = [list(graph.add_nodes_from(["source"]))]
    layers.extend(list(graph.add_nodes_from(range(chip_dim))) for _ in range(routing_layers + 1))
    layers.append(list(graph.add_nodes_from(["sink"])))

    graph.add_edge(layers[0][0], layers[1][input_port], 0.0)
    for layer in range(routing_layers):
        tops = mzi_top_modes(chip_dim, layer)
        sources, targets = layers[layer + 1], layers[layer + 2]
        lateness = lateness_weight * (routing_layers - 1 - layer)
        for mode in range(chip_dim):
            top = mzi_top_mode(chip_dim, layer, mode)
            if top is None:
                graph.add_edge(sources[mode], targets[mode], 0.0)
            elif (layer, top) not in blocked_mzis:
                index = offsets[layer] + tops.index(top)
                partner = 2 * top + 1 - mode
                if bar_fidelities[index] > 0:
                    graph.add_edge(sources[mode], targets[mode], _loss_cost([bar_fidelities[index]]))
                if cross_fidelities[index] > 0:
                    graph.add_edge(sources[mode], targets[partner], _loss_cost([cross_fidelities[index]]) + lateness)
    for mode in exit_modes:
        graph.add_edge(layers[-2][mode], layers[-1][0], 0.0)

    return RoutingGraph(graph=graph, layers=layers)
