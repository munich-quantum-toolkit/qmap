# Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
# Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
# All rights reserved.
#
# SPDX-License-Identifier: MIT
#
# Licensed under the MIT License

"""Perceval-based evaluation of the photonic compiler against a fixed baseline.

This module reproduces the paper's benchmark: it takes a compiled subcircuit
(the compiler's :class:`~mqt.qmap.ph.subcircuit_compilation.CompilationResult`)
and simulates it on Perceval, comparing it to a fixed dual-rail baseline
placement. It lives in ``eval/ph`` because it depends on Perceval, which is
not a dependency of the installed ``mqt.qmap.ph`` compiler.

The evaluation is split into building blocks so that a sweep can compile once
and simulate many phase-error levels:

* :func:`compile_baseline` - phase optimization for the fixed baseline placement.
* :func:`compute_ideal_distribution` - noise-free reference distribution.
* :func:`simulate_placement` - lossy, phase-noisy Perceval simulation of one
  compiled placement.

:func:`evaluate_subcircuit` combines them for a single phase-error level.
"""

from __future__ import annotations

import time
from dataclasses import dataclass
from typing import Any

import numpy as np
import perceval as pcvl
import torch
from baseline import embed_target_unitary_into_chip, get_baseline_active_cols
from perceval import algorithm
from perceval_simulation import (
    SIMULATION_BACKEND,
    convert_input_ports,
    create_mzi_chip,
    evaluate_chip_performance,
    simulate_with_loss,
)

from mqt.qmap.ph.subcircuit_compilation import CompilationResult, OptimizationConfig
from mqt.qmap.ph.unitary_to_phase_compilation import optimize_unitary_subcircuit_parameters


@dataclass
class RunMetrics:
    """Metrics for a single evaluated strategy (proposed compiler or baseline).

    Attributes:
        performance: Metrics (coincidence rate, TVD, etc.) as returned by
            :func:`perceval_simulation.evaluate_chip_performance`.
        loss: Final fidelity loss of the optimization.
        compute_time: Wall-clock seconds for the optimization (routing +
            optimization for the proposed compiler).
    """

    performance: dict[str, Any]
    loss: float
    compute_time: float


@dataclass
class RunResult:
    """Output of a single :func:`evaluate_subcircuit` call.

    Attributes:
        proposed: :class:`RunMetrics` for the proposed compiler.
        baseline: :class:`RunMetrics` for the fixed dual-rail baseline strategy.
    """

    proposed: RunMetrics
    baseline: RunMetrics


@dataclass
class BaselineCompilation:
    """Compiled phases and ports of the fixed baseline placement.

    Attributes:
        phases_grid: ``(chip_dim, chip_dim)`` phase grid, rows are modes and
            columns are MZI layers.
        input_ports: Physical modes the photons are injected into.
        output_ports: Physical modes of the computation zone.
        loss: Fidelity loss of the returned phases.
        compute_time: Wall-clock seconds for the optimization.
    """

    phases_grid: torch.Tensor
    input_ports: list[int]
    output_ports: list[int]
    loss: float
    compute_time: float


def compile_baseline(
    target_unitary: torch.Tensor,
    beam_splitter_reflectivities: list[float],
    chip_dim: int,
    config: OptimizationConfig,
    target_unitary_embedded: torch.Tensor | None = None,
) -> BaselineCompilation:
    """Optimize phase-shifter parameters for the fixed baseline placement.

    The baseline places the target on modes ``0 .. target_dim - 1`` without
    routing and optimizes the full chip against the target embedded into a
    chip-sized identity.

    Args:
        target_unitary: Target unitary of shape ``(target_dim, target_dim)``.
        beam_splitter_reflectivities: Flat chip beam-splitter reflectivities.
        chip_dim: Number of spatial modes on the chip.
        config: Optimization hyperparameters.
        target_unitary_embedded: Precomputed embedding of ``target_unitary``;
            computed here when ``None``.

    Returns:
        The baseline phases, ports, fidelity loss, and compute time.
    """
    target_dim = int(target_unitary.shape[0])
    if target_unitary_embedded is None:
        target_unitary_embedded = embed_target_unitary_into_chip(
            target_unitary.cpu().numpy(), chip_dim=chip_dim, target_dim=target_dim
        )
    active_cols = get_baseline_active_cols(target_dim)

    start = time.perf_counter()
    result = optimize_unitary_subcircuit_parameters(
        target_unitary=target_unitary_embedded,
        beam_splitter_reflectivities=torch.as_tensor(beam_splitter_reflectivities, dtype=torch.float64),
        lr=config.lr,
        threshold=config.threshold,
        active_cols=active_cols,
        max_iterations=config.max_iterations,
        exclude_edge_phase_shifters=config.exclude_edge_phase_shifters,
        early_stop_patience=50,
        # Deliberately stricter than the proposed path's 1e-4: the baseline optimizes the
        # full chip-sized embedding and keeps refining on smaller gains before early stopping.
        # Both thresholds are baked into the calibrated regression bounds, so aligning them
        # would shift the baseline metrics and is intentionally avoided.
        min_improvement=1e-6,
    )
    compute_time = time.perf_counter() - start

    return BaselineCompilation(
        # phase_shifter_params is already the (chip_dim, chip_dim) grid the optimizer trains natively.
        phases_grid=result.phase_shifter_params.detach(),
        input_ports=active_cols,
        output_ports=list(range(target_dim)),
        loss=result.best_loss,
        compute_time=compute_time,
    )


def phases_to_grid(phases: list[float], chip_dim: int) -> torch.Tensor:
    """Rebuild the ``(chip_dim, chip_dim)`` grid from a column-major flat phase list.

    Args:
        phases: Flat phase list as in :attr:`CompilationResult.phases`.
        chip_dim: Number of spatial modes on the chip.

    Returns:
        Phase grid with modes as rows and MZI layers as columns.
    """
    return torch.tensor(phases, dtype=torch.float64).reshape(chip_dim, chip_dim).t()


def compute_ideal_distribution(target_unitary: torch.Tensor) -> dict:
    """Compute the ground-truth output distribution via ideal Perceval simulation.

    Used as the reference for both the proposed and baseline strategies: both
    share the same target unitary and input state, so a single ideal
    distribution is the correct comparison point for either.

    Args:
        target_unitary: Target unitary tensor of shape ``(target_dim, target_dim)``.

    Returns:
        The ideal probability distribution over computation-zone states, keyed
        by :class:`perceval.BasicState`.
    """
    target_dim = int(target_unitary.shape[0])
    pcvl_u = pcvl.Unitary(pcvl.MatrixN(target_unitary))

    ground_truth_processor = pcvl.Processor(m_circuit=target_dim, backend=SIMULATION_BACKEND)
    ground_truth_processor.add(mode_mapping=list(range(target_dim)), component=pcvl_u)
    ground_truth_processor.with_input(pcvl.BasicState([1, 0] * (target_dim // 2)))

    return algorithm.Sampler(ground_truth_processor).probs()["results"]


def simulate_placement(
    phases_grid: torch.Tensor,
    input_ports: list[int],
    output_ports: list[int],
    beam_splitter_reflectivities: list[float],
    input_transmissions: list[float],
    output_transmissions: list[float],
    ideal_distribution: dict,
    phase_error: float,
    exclude_edge_phase_shifters: bool = False,
    rng: np.random.Generator | int | None = None,
) -> dict[str, Any]:
    """Simulate one compiled placement on the lossy, phase-noisy chip.

    Gaussian phase noise with standard deviation ``phase_error`` is added to the
    compiled phases right before simulation, so one compilation can be evaluated
    at several noise levels.

    Args:
        phases_grid: ``(chip_dim, chip_dim)`` compiled phase grid.
        input_ports: Physical modes the photons are injected into.
        output_ports: Physical modes of the computation zone.
        beam_splitter_reflectivities: Flat chip beam-splitter reflectivities.
        input_transmissions: Per-mode input transmission coefficients.
        output_transmissions: Per-mode output transmission coefficients.
        ideal_distribution: Reference distribution from
            :func:`compute_ideal_distribution`.
        phase_error: Standard deviation of the Gaussian phase noise.
        exclude_edge_phase_shifters: Whether the corner phase shifters are absent.
        rng: Source of the phase noise (see :func:`create_mzi_chip`).

    Returns:
        The performance dictionary of :func:`evaluate_chip_performance`.
    """
    chip_dim = len(input_transmissions)
    chip = create_mzi_chip(
        beam_splitter_reflectivities,
        phases_grid,
        phase_error=phase_error,
        chip_size=chip_dim,
        exclude_edge_phase_shifters=exclude_edge_phase_shifters,
        rng=rng,
    )
    _, probability_distribution = simulate_with_loss(
        chip,
        chip_dim,
        # input_ports are physical mode indices; Perceval needs an occupancy vector.
        input_state=convert_input_ports(input_ports, chip_dim),
        input_transmissions=input_transmissions,
        output_transmissions=output_transmissions,
    )
    return evaluate_chip_performance(
        raw_results=probability_distribution,
        ideal_baseline=ideal_distribution,
        target_modes=output_ports,
        required_photons=len(input_ports),
        output_transmissions=output_transmissions,
    )


def evaluate_subcircuit(
    compilation: CompilationResult,
    beam_splitter_reflectivities: list[float],
    input_transmissions: list[float],
    output_transmissions: list[float],
    target_unitary: torch.Tensor,
    target_unitary_embedded: torch.Tensor,
    phase_error: float,
    config: OptimizationConfig | None = None,
    phase_noise_seed: np.random.Generator | int | None = None,
) -> RunResult:
    """Evaluate a compiled subcircuit against the baseline via Perceval simulation.

    Takes the output of :func:`~mqt.qmap.ph.subcircuit_compilation.compile_subcircuit`
    and simulates the resulting chip, comparing it to a fixed dual-rail baseline
    placement (first ``target_dim`` modes, no routing). Both are simulated on the
    same hardware model (beam-splitter imperfections, phase noise, input/output
    transmission losses) and their output distributions are compared to an ideal
    Perceval simulation.

    Args:
        compilation: The :class:`~mqt.qmap.ph.subcircuit_compilation.CompilationResult`
            returned by :func:`~mqt.qmap.ph.subcircuit_compilation.compile_subcircuit`
            for the same target unitary and chip.
        beam_splitter_reflectivities: Flat list of measured chip beam-splitter
            reflectivities ordered MZI-by-MZI as in/out pairs, layer by layer.
        input_transmissions: Per-mode input transmission coefficients, a list
            of length ``chip_dim``. Its length determines ``chip_dim``.
        output_transmissions: Per-mode output transmission coefficients, a
            list of length ``chip_dim``.
        target_unitary: Target unitary tensor of shape ``(target_dim, target_dim)``.
            Its first dimension determines ``target_dim``.
        target_unitary_embedded: ``target_unitary`` embedded into a ``(chip_dim, chip_dim)``
            identity matrix (used by the baseline optimizer).
        phase_error: Standard deviation of Gaussian phase noise applied to
            each phase shifter during Perceval simulation.
        config: Optimization hyperparameters. Defaults to
            :class:`~mqt.qmap.ph.subcircuit_compilation.OptimizationConfig` with
            all defaults when ``None``.
        phase_noise_seed: Source of randomness for the Gaussian phase noise.
            Accepts a :class:`numpy.random.Generator`, an integer seed, or
            ``None`` (default). When ``None``, the proposed and baseline chips
            each draw fresh, non-reproducible noise from OS entropy. When a
            generator or integer is given, a single generator is shared across
            both chips so the whole evaluation is reproducible while the two
            chips still see independent (sequential) noise draws.

    Returns:
        A :class:`RunResult` containing performance metrics, final losses, and
        compute times for both the proposed compiler and the baseline.

    Note:
        This step requires a classical simulation of the chip and is intended
        for reproducing benchmark results; it is not needed to drive real
        hardware.
    """
    if config is None:
        config = OptimizationConfig()

    chip_dim = len(input_transmissions)

    # When a seed is supplied, share one generator across both chips so the
    # evaluation is reproducible; ``None`` draws fresh entropy per chip.
    noise_rng = None if phase_noise_seed is None else np.random.default_rng(phase_noise_seed)

    baseline = compile_baseline(
        target_unitary,
        beam_splitter_reflectivities,
        chip_dim,
        config,
        target_unitary_embedded=target_unitary_embedded,
    )
    ideal_distribution = compute_ideal_distribution(target_unitary)

    hardware = {
        "beam_splitter_reflectivities": beam_splitter_reflectivities,
        "input_transmissions": input_transmissions,
        "output_transmissions": output_transmissions,
        "ideal_distribution": ideal_distribution,
        "phase_error": phase_error,
        "exclude_edge_phase_shifters": config.exclude_edge_phase_shifters,
        "rng": noise_rng,
    }
    # Proposed first, then baseline: both draw from the shared noise generator in this order.
    performance = simulate_placement(
        phases_to_grid(compilation.phases, chip_dim),
        compilation.input_ports,
        compilation.output_ports,
        **hardware,
    )
    baseline_performance = simulate_placement(
        baseline.phases_grid,
        baseline.input_ports,
        baseline.output_ports,
        **hardware,
    )

    return RunResult(
        proposed=RunMetrics(
            performance=performance,
            loss=compilation.loss,
            compute_time=compilation.compute_time,
        ),
        baseline=RunMetrics(
            performance=baseline_performance,
            loss=baseline.loss,
            compute_time=baseline.compute_time,
        ),
    )
