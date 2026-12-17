# Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
# Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
# All rights reserved.
#
# SPDX-License-Identifier: MIT
#
# Licensed under the MIT License

"""Photonic MZI-mesh subcircuit compiler."""

from __future__ import annotations

import time
from dataclasses import dataclass

import torch

from . import routing
from .unitary_to_phase_compilation import optimize_unitary_subcircuit_parameters


@dataclass
class OptimizationConfig:
    """Hyperparameters for the phase-shifter optimization.

    Attributes:
        lr: Initial Adam learning rate.
        threshold: Fidelity-loss value below which optimization terminates
            early.
        max_iterations: Maximum gradient steps.
        exclude_edge_phase_shifters: If ``True``, the two edge phase
            shifters are excluded from the parameter set.
        optimize_routing_parameters: If ``True``, routing MZI cells
            contribute a single trainable degree of freedom.
        routing_cross_weight: Expected transmission of one cross for the input
            port selection, in ``(0, 1]``. ``None`` uses the mean cross
            fidelity of the chip. ``1.0`` selects input ports by transmission
            alone.
        routing_lateness_weight: Extra routing cost of a cross per remaining
            routing layer. A positive value moves crosses toward the
            computation zone, which keeps photons out of the computation zone
            modes until they need to enter. ``0.0`` routes by loss alone.
        routing_search_limit: Maximum number of states that the exact routing
            search expands before the compiler gives up. This search runs only
            if faster passes fail and can take exponential time.
    """

    lr: float = 0.05
    threshold: float = 1e-6
    max_iterations: int = 1000
    exclude_edge_phase_shifters: bool = False
    optimize_routing_parameters: bool = False
    routing_cross_weight: float | None = None
    routing_lateness_weight: float = routing.DEFAULT_LATENESS_WEIGHT
    routing_search_limit: int = routing.DEFAULT_SEARCH_LIMIT


@dataclass
class CompilationResult:
    """Output of a single :func:`compile_subcircuit` call.

    This is the end-user result of compiling a target unitary onto a physical
    chip. It carries everything needed to drive the hardware: the phase-shifter
    values to program, and the input/output ports the photons enter and leave on.

    Attributes:
        phases: Flat list of ``chip_dim ** 2`` phase-shifter angles in
            column-major (layer-by-layer) order - every mode phase of layer 0,
            then every mode phase of layer 1, and so on. The value for spatial
            mode ``r`` in MZI layer ``c`` is at index ``c * chip_dim + r``.
            These are the values to program onto the chip.
        input_ports: Physical mode into which each photon is injected,
            ordered from the upper photon to the lower photon, length
            ``target_dim // 2``.
        output_ports: Physical mode indices of the computation zone where the
            output photons are measured, length ``target_dim``.
        output_phases: Phase on each output port, in the order of
            ``output_ports``. These phases maximize the overlap with the
            target. You can omit them when counting photons at these ports.
        loss: Fidelity loss of ``phases`` together with ``output_phases``.
        compute_time: Elapsed seconds for routing and phase optimization.
    """

    phases: list[float]
    input_ports: list[int]
    output_ports: list[int]
    output_phases: list[float]
    loss: float
    compute_time: float


def compile_subcircuit(
    beam_splitter_reflectivities: list[float],
    input_transmissions: list[float],
    output_transmissions: list[float],
    target_unitary: torch.Tensor,
    config: OptimizationConfig | None = None,
) -> CompilationResult:
    """Compile a target unitary onto the chip and return the phases to program.

    ``chip_dim`` is derived from ``len(input_transmissions)`` and
    ``target_dim`` from ``target_unitary.shape[0]``.

    The compiler routes each photon from its input port to the computation
    zone without shared MZIs, independent of the target operation (see
    :func:`routing.route_photons`). It then optimizes the phase-shifter
    parameters for these routes.

    Args:
        beam_splitter_reflectivities: Flat list of measured chip beam-splitter
            reflectivities ordered MZI-by-MZI as in/out pairs, layer by layer.
        input_transmissions: Per-mode input transmission coefficients, a list
            of length ``chip_dim``. Its length determines ``chip_dim``.
        output_transmissions: Per-mode output transmission coefficients, a
            list of length ``chip_dim``.
        target_unitary: Target unitary tensor of shape ``(target_dim, target_dim)``.
            Its first dimension determines ``target_dim``.
        config: Optimization hyperparameters. Defaults to
            :class:`OptimizationConfig` with all defaults when ``None``.

    Returns:
        A :class:`CompilationResult` containing the flat phase-shifter list to
        program, the input/output ports, the final fidelity loss, and the
        compilation compute time.

    Raises:
        ValueError: If ``target_unitary`` is not a square, even-dimensioned,
            finite complex matrix with ``target_dim < chip_dim``; if either
            transmission vector does not have exactly ``chip_dim`` finite values
            in ``[0, 1]``; or if ``beam_splitter_reflectivities`` does not have
            exactly ``chip_dim * (chip_dim - 1)`` finite values in ``[0, 1]``;
            if ``config.routing_cross_weight`` is not in ``(0, 1]`` or
            ``config.routing_lateness_weight`` is negative, not finite, or so
            large that the routing cost overflows; if
            ``config.routing_search_limit`` is not positive; if no MZI-disjoint
            routes with nonzero transmission exist; or if the exact routing
            search reaches ``config.routing_search_limit`` first.

    Note:
        No hardware simulation is performed, so this step is suitable
        for chips too large to simulate classically.
    """
    if config is None:
        config = OptimizationConfig()

    if target_unitary.ndim != 2 or target_unitary.shape[0] != target_unitary.shape[1]:
        msg = f"target_unitary must be a square 2D matrix, got shape {tuple(target_unitary.shape)}."
        raise ValueError(msg)
    if not torch.is_complex(target_unitary):
        msg = f"target_unitary must have a complex dtype, got {target_unitary.dtype}."
        raise ValueError(msg)
    if not bool(torch.isfinite(target_unitary).all()):
        msg = "target_unitary must contain only finite values."
        raise ValueError(msg)

    chip_dim = len(input_transmissions)
    target_dim = int(target_unitary.shape[0])

    start = time.perf_counter()
    placement = routing.route_photons(
        target_dim,
        input_transmissions,
        output_transmissions,
        beam_splitter_reflectivities,
        cross_weight=config.routing_cross_weight,
        lateness_weight=config.routing_lateness_weight,
        search_limit=config.routing_search_limit,
    )
    movement_mask = routing.route_to_movement_mask(placement, chip_dim, target_dim)
    input_ports, output_ports = placement.input_ports, placement.output_ports

    result = optimize_unitary_subcircuit_parameters(
        target_unitary=target_unitary,
        beam_splitter_reflectivities=torch.as_tensor(beam_splitter_reflectivities, dtype=torch.float64),
        movement_mask=movement_mask,
        lr=config.lr,
        threshold=config.threshold,
        active_cols=input_ports,
        active_cols_target=list(range(0, target_dim, 2)),
        output_rows=output_ports,
        max_iterations=config.max_iterations,
        exclude_edge_phase_shifters=config.exclude_edge_phase_shifters,
        optimize_routing_parameters=config.optimize_routing_parameters,
    )
    return CompilationResult(
        phases=result.phase_shifter_params.t().flatten().tolist(),
        input_ports=input_ports,
        output_ports=output_ports,
        output_phases=result.output_phases.tolist(),
        loss=result.best_loss,
        compute_time=time.perf_counter() - start,
    )
