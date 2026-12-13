# Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
# Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
# All rights reserved.
#
# SPDX-License-Identifier: MIT
#
# Licensed under the MIT License

"""Checkpointed sweep over virtual chips, target unitaries, and phase-error levels.

The sweep is split into *work units*. A work unit is one
``(num_modes, target_dim, chip, unitary, repeat)`` combination. It compiles the
proposed placement and the baseline **once** and then simulates both at every
configured phase-error level, because neither compilation depends on the noise.

Every chip size gets ``num_chips`` independently sampled virtual chips, each with
its own beam-splitter reflectivities and input/output transmissions, so results
are averaged over hardware realizations and not only over target unitaries.

All randomness is derived from ``base_seed`` and the work-unit key, so results
are independent of execution order and worker count, and an interrupted run can
be resumed (see :class:`results.ResultStore`).
"""

from __future__ import annotations

import time
from concurrent.futures import FIRST_COMPLETED, ProcessPoolExecutor, wait
from dataclasses import asdict, dataclass, field
from itertools import product
from multiprocessing import get_context
from typing import TYPE_CHECKING, Any

import numpy as np
import torch
from evaluation import compile_baseline, compute_ideal_distribution, phases_to_grid, simulate_placement
from hardware_model import generate_beam_splitter_matrix
from random_unitary import get_haar_random_unitary
from results import UNIT_KEY_COLUMNS, ResultStore

from mqt.qmap.ph.subcircuit_compilation import OptimizationConfig, compile_subcircuit

if TYPE_CHECKING:
    import os
    import pathlib
    from collections.abc import Callable, Iterable

    import pandas as pd

# Independent random streams derived from ``base_seed``.
_CHIP_STREAM = 0
_TORCH_STREAM = 1
_NOISE_STREAM = 2


def derive_seed(*key: int) -> int:
    """Derive a 32-bit seed from non-negative integers via :class:`numpy.random.SeedSequence`.

    Args:
        key: Non-negative integers identifying the random stream.

    Returns:
        A seed that is statistically independent for different keys.
    """
    return int(np.random.SeedSequence([int(k) for k in key]).generate_state(1, dtype=np.uint32)[0])


@dataclass(frozen=True)
class Setup:
    """A single (chip_size, target_dim) hardware configuration."""

    num_modes: int
    target_dim: int


def build_valid_setups(
    num_modes_list: Iterable[int],
    target_dims_list: Iterable[int],
) -> list[Setup]:
    """Return the valid :class:`Setup` combinations from candidate axes.

    Forms the Cartesian product of ``num_modes_list`` and ``target_dims_list``
    and keeps only combinations that describe a buildable chip: both
    ``num_modes`` and ``target_dim`` even, and ``target_dim <= num_modes``.

    This is a sweep helper: it is meant to be handed *candidate* lists, so
    invalid combinations are silently skipped rather than raised, and an empty
    result simply means no candidate pair was valid.

    Args:
        num_modes_list: Candidate chip mode counts.
        target_dims_list: Candidate target unitary dimensions.

    Returns:
        List of valid :class:`Setup` instances (possibly empty).
    """
    even_num_modes = [n for n in num_modes_list if n % 2 == 0]
    even_target_dims = [t for t in target_dims_list if t % 2 == 0]
    return [
        Setup(num_modes=num_modes, target_dim=target_dim)
        for num_modes, target_dim in product(even_num_modes, even_target_dims)
        if target_dim <= num_modes
    ]


@dataclass(frozen=True)
class WorkUnit:
    """One compilation of one target unitary on one virtual chip."""

    num_modes: int
    target_dim: int
    chip_index: int
    unitary_index: int
    repeat: int

    def key(self) -> tuple[int, int, int, int, int]:
        """Return the identifying tuple, matching the raw-table key columns."""
        return (self.num_modes, self.target_dim, self.chip_index, self.unitary_index, self.repeat)


@dataclass(frozen=True)
class CollectionConfig:
    """Full description of a data-collection sweep.

    Attributes:
        setups: ``(num_modes, target_dim)`` combinations to evaluate.
        phase_errors: Phase-noise standard deviations simulated for every compilation.
        num_chips: Virtual chips sampled per chip size. Chips are shared by all
            target dimensions of the same size.
        num_unitaries: Haar-random target unitaries per setup. The same unitaries
            are used on every chip, so chips are compared on equal targets.
        repeats_per_unitary: Compilations per (chip, unitary) with different
            phase initializations.
        base_seed: Root seed for chips, phase initializations, and phase noise.
        consider_input_losses: Sample input transmissions; otherwise all ones.
        consider_output_losses: Sample output transmissions; otherwise all ones.
        ideal_beam_splitters: Use ideal 50/50 beam splitters instead of the
            statistical model of :func:`generate_beam_splitter_matrix`.
        transmission_low: Lower bound of the ``Uniform(transmission_low, 1)``
            transmission model. Each chip's samples are normalized so the best
            mode is 1, matching the measured QCE'26 hardware data.
        reflectivity_stats: ``(mean, std, average intra-MZI difference)`` of the
            sampled beam splitter reflectivities.
        optimization: Hyperparameters for the proposed and baseline optimizers.
    """

    setups: tuple[Setup, ...]
    phase_errors: tuple[float, ...] = (0.0, 0.015, 0.03)
    num_chips: int = 10
    num_unitaries: int = 10
    repeats_per_unitary: int = 3
    base_seed: int = 0
    consider_input_losses: bool = True
    consider_output_losses: bool = True
    ideal_beam_splitters: bool = False
    transmission_low: float = 0.7
    reflectivity_stats: tuple[float, float, float] = (0.552, 0.038, 0.019)
    optimization: OptimizationConfig = field(default_factory=OptimizationConfig)

    def __post_init__(self) -> None:
        """Normalize sequences to tuples and validate the sweep dimensions.

        Raises:
            ValueError: If a sweep dimension is empty or a value is out of range.
        """
        object.__setattr__(self, "setups", tuple(self.setups))
        object.__setattr__(self, "phase_errors", tuple(float(p) for p in self.phase_errors))
        if not self.setups:
            msg = "setups must not be empty."
            raise ValueError(msg)
        if not self.phase_errors or len(set(self.phase_errors)) != len(self.phase_errors):
            msg = f"phase_errors must be non-empty and unique, got {self.phase_errors}."
            raise ValueError(msg)
        for name in ("num_chips", "num_unitaries", "repeats_per_unitary"):
            if getattr(self, name) < 1:
                msg = f"{name} must be >= 1, got {getattr(self, name)}."
                raise ValueError(msg)
        if self.base_seed < 0:
            msg = f"base_seed must be non-negative, got {self.base_seed}."
            raise ValueError(msg)
        if not 0.0 <= self.transmission_low <= 1.0:
            msg = f"transmission_low must be in [0, 1], got {self.transmission_low}."
            raise ValueError(msg)

    def work_units(self) -> list[WorkUnit]:
        """Return all work units of the sweep.

        Units are ordered repeat-major, then unitary, chip, and setup, so a
        partial run already covers every chip and setup with some data.

        Returns:
            Work units in execution order.
        """
        return [
            WorkUnit(setup.num_modes, setup.target_dim, chip, unitary, repeat)
            for repeat in range(self.repeats_per_unitary)
            for unitary in range(self.num_unitaries)
            for chip in range(self.num_chips)
            for setup in self.setups
        ]

    def chip_sizes(self) -> list[int]:
        """Return the distinct chip sizes of the sweep in ascending order."""
        return sorted({setup.num_modes for setup in self.setups})

    def to_dict(self) -> dict[str, Any]:
        """Return a JSON-serializable representation."""
        data = asdict(self)
        data["setups"] = [asdict(setup) for setup in self.setups]
        data["phase_errors"] = list(self.phase_errors)
        return data

    @classmethod
    def from_dict(cls, data: dict[str, Any]) -> CollectionConfig:
        """Rebuild a configuration from :meth:`to_dict` output."""
        data = dict(data)
        data["setups"] = tuple(Setup(**setup) for setup in data["setups"])
        data["phase_errors"] = tuple(data["phase_errors"])
        data["reflectivity_stats"] = tuple(data["reflectivity_stats"])
        data["optimization"] = OptimizationConfig(**data["optimization"])
        return cls(**data)


@dataclass(frozen=True)
class Chip:
    """One sampled virtual chip."""

    num_modes: int
    chip_index: int
    seed: int
    beam_splitter_reflectivities: list[float]
    input_transmissions: list[float]
    output_transmissions: list[float]


def sample_transmissions(num_modes: int, low: float, rng: np.random.Generator) -> np.ndarray:
    """Sample per-mode transmissions from ``Uniform(low, 1)``, normalized so the best mode is 1.

    Args:
        num_modes: Number of spatial modes.
        low: Lower bound of the uniform distribution.
        rng: Random generator.

    Returns:
        Transmission coefficients with maximum 1.
    """
    raw = rng.uniform(low, 1.0, size=num_modes)
    return raw / np.max(raw)


def generate_chip(num_modes: int, chip_index: int, config: CollectionConfig) -> Chip:
    """Sample the virtual chip ``chip_index`` of size ``num_modes``.

    Args:
        num_modes: Number of spatial modes.
        chip_index: Index of the chip within its size.
        config: Sweep configuration (seed and hardware model).

    Returns:
        The sampled chip. Identical inputs always give the identical chip.
    """
    seed = derive_seed(config.base_seed, _CHIP_STREAM, num_modes, chip_index)
    rng = np.random.default_rng(seed)
    mean, std, diff = config.reflectivity_stats
    bs = generate_beam_splitter_matrix(
        chip_size=num_modes,
        ideal_bs=config.ideal_beam_splitters,
        rng=rng,
        target_mean=mean,
        target_std=std,
        target_avg_abs_diff=diff,
    )
    ones = np.ones(num_modes)
    input_t = sample_transmissions(num_modes, config.transmission_low, rng) if config.consider_input_losses else ones
    output_t = sample_transmissions(num_modes, config.transmission_low, rng) if config.consider_output_losses else ones
    return Chip(
        num_modes=num_modes,
        chip_index=chip_index,
        seed=seed,
        beam_splitter_reflectivities=bs.tolist(),
        input_transmissions=input_t.tolist(),
        output_transmissions=output_t.tolist(),
    )


def run_work_unit(
    unit: WorkUnit, chip: Chip, config: CollectionConfig
) -> tuple[list[dict[str, Any]], dict[str, np.ndarray]]:
    """Compile one target on one chip and simulate it at every phase-error level.

    Args:
        unit: The work unit to run.
        chip: The virtual chip of ``unit``.
        config: Sweep configuration.

    Returns:
        One raw-table row per phase-error level, and the arrays needed to
        reproduce the unit without rerunning the compiler: the target unitary,
        the compiled phase grids, ports and route of both strategies, and the
        standard-normal phase noise drawn for each strategy (the noise at a
        level is ``phase_error`` times this draw).
    """
    unitary_seed = unit.target_dim * 1000 + unit.unitary_index
    target_unitary = get_haar_random_unitary(
        unit.target_dim, torch.Generator().manual_seed(unitary_seed), dtype=torch.complex128
    )
    torch_seed = derive_seed(config.base_seed, _TORCH_STREAM, *unit.key())
    noise_seed = derive_seed(config.base_seed, _NOISE_STREAM, *unit.key())

    # Seeds the phase initialization of both the proposed and the baseline optimizer.
    torch.manual_seed(torch_seed)
    compilation = compile_subcircuit(
        beam_splitter_reflectivities=chip.beam_splitter_reflectivities,
        input_transmissions=chip.input_transmissions,
        output_transmissions=chip.output_transmissions,
        target_unitary=target_unitary,
        config=config.optimization,
    )
    baseline = compile_baseline(target_unitary, chip.beam_splitter_reflectivities, unit.num_modes, config.optimization)
    ideal_distribution = compute_ideal_distribution(target_unitary)
    proposed_grid = phases_to_grid(compilation.phases, unit.num_modes)

    # The proposed and the baseline simulation draw their noise one after the other from the
    # same generator; Generator.normal(0, s) equals s * standard_normal() for the same state.
    noise_draw = np.random.default_rng(noise_seed)
    shape = (unit.num_modes, unit.num_modes)
    arrays = {
        "target_unitary": target_unitary.numpy(),
        "proposed_phases": proposed_grid.numpy(),
        "proposed_input_ports": np.asarray(compilation.input_ports),
        "proposed_output_ports": np.asarray(compilation.output_ports),
        "proposed_route": np.asarray(compilation.route),
        "proposed_fidelity_loss": np.asarray(compilation.loss),
        "baseline_phases": baseline.phases_grid.numpy(),
        "baseline_input_ports": np.asarray(baseline.input_ports),
        "baseline_output_ports": np.asarray(baseline.output_ports),
        "baseline_fidelity_loss": np.asarray(baseline.loss),
        "proposed_noise": noise_draw.standard_normal(shape),
        "baseline_noise": noise_draw.standard_normal(shape),
        "seeds": np.asarray([chip.seed, unitary_seed, torch_seed, noise_seed]),
    }

    rows = []
    for phase_error in config.phase_errors:
        # Re-seeding per level gives common random numbers: the noise is phase_error * z with
        # the same standard-normal draw z at every level, so the levels differ only in strength.
        noise_rng = np.random.default_rng(noise_seed)
        hardware = {
            "beam_splitter_reflectivities": chip.beam_splitter_reflectivities,
            "input_transmissions": chip.input_transmissions,
            "output_transmissions": chip.output_transmissions,
            "ideal_distribution": ideal_distribution,
            "phase_error": phase_error,
            "exclude_edge_phase_shifters": config.optimization.exclude_edge_phase_shifters,
            "rng": noise_rng,
        }
        start = time.perf_counter()
        proposed = simulate_placement(proposed_grid, compilation.input_ports, compilation.output_ports, **hardware)
        reference = simulate_placement(baseline.phases_grid, baseline.input_ports, baseline.output_ports, **hardware)
        simulation_time = time.perf_counter() - start

        rows.append({
            **dict(zip(UNIT_KEY_COLUMNS, unit.key(), strict=True)),
            "phase_error": phase_error,
            "proposed_coincidence_rate": float(proposed["coincidence_rate"]),
            "baseline_coincidence_rate": float(reference["coincidence_rate"]),
            "coincidence_rate_gain": float(proposed["coincidence_rate"] - reference["coincidence_rate"]),
            "proposed_tvd": float(proposed["tvd"]),
            "baseline_tvd": float(reference["tvd"]),
            "tvd_difference": float(proposed["tvd"] - reference["tvd"]),
            "proposed_light_leakage": proposed["light_leakage"],
            "baseline_light_leakage": reference["light_leakage"],
            "light_leakage_difference": proposed["light_leakage"] - reference["light_leakage"],
            "proposed_detected_light_leakage": proposed["detected_light_leakage"],
            "baseline_detected_light_leakage": reference["detected_light_leakage"],
            "proposed_photon_loss": proposed["photon_loss"],
            "baseline_photon_loss": reference["photon_loss"],
            "proposed_fidelity_loss": float(compilation.loss),
            "baseline_fidelity_loss": float(baseline.loss),
            "proposed_input_ports": str(compilation.input_ports),
            "proposed_output_ports": str(compilation.output_ports),
            "proposed_compile_time_s": compilation.compute_time,
            "baseline_compile_time_s": baseline.compute_time,
            "simulation_time_s": simulation_time,
            "unitary_seed": unitary_seed,
            "torch_seed": torch_seed,
            "noise_seed": noise_seed,
        })
    return rows, arrays


def _init_worker() -> None:
    """Keep each worker process single-threaded so parallel workers do not oversubscribe the CPU."""
    torch.set_num_threads(1)


def collect(
    config: CollectionConfig,
    run_dir: str | os.PathLike[str] | pathlib.Path,
    workers: int = 1,
    log: Callable[[str], None] = print,
    full_report_interval_s: float = 60.0,
) -> pd.DataFrame:
    """Run (or resume) a sweep and checkpoint after every finished work unit.

    Results are written to ``run_dir`` (see :class:`results.ResultStore`
    for the file layout). Units already complete in ``run_dir`` are skipped, so
    rerunning after an interruption, or with more chips, unitaries, repeats,
    setups, or phase-error levels, only computes what is missing.

    Args:
        config: Sweep configuration.
        run_dir: Output directory of the run.
        workers: Number of worker processes. ``1`` runs in-process.
        log: Callback receiving one progress line per finished unit.
        full_report_interval_s: Minimum seconds between refreshes of the Excel
            file and the plots; both are always written when the call ends.

    Returns:
        The complete raw table of the run.
    """
    chips = {(n, c): generate_chip(n, c, config) for n in config.chip_sizes() for c in range(config.num_chips)}
    store = ResultStore(run_dir, config, chips.values(), full_report_interval_s=full_report_interval_s)
    units = config.work_units()
    pending = [unit for unit in units if not store.is_complete(unit)]
    done_before = len(units) - len(pending)
    log(
        f"{len(units)} work units, {done_before} already complete, {len(pending)} to run "
        f"with {workers} worker(s). Results: {store.run_dir}"
    )

    start = time.perf_counter()

    def record(index: int, unit: WorkUnit, result: tuple[list[dict[str, Any]], dict[str, np.ndarray]]) -> None:
        rows, arrays = result
        store.add(unit, rows, arrays)
        elapsed = time.perf_counter() - start
        eta = elapsed / index * (len(pending) - index)
        gains = ", ".join(f"pe={r['phase_error']:g}: {r['coincidence_rate_gain']:+.3f}" for r in rows)
        log(
            f"[{done_before + index}/{len(units)}] modes={unit.num_modes} target={unit.target_dim} "
            f"chip={unit.chip_index} unitary={unit.unitary_index} repeat={unit.repeat} | CR gain {gains} "
            f"| elapsed {elapsed / 60:.1f} min, ETA {eta / 60:.1f} min"
        )

    try:
        if workers <= 1:
            for index, unit in enumerate(pending, start=1):
                record(index, unit, run_work_unit(unit, chips[unit.num_modes, unit.chip_index], config))
        else:
            _run_parallel(pending, chips, config, workers, record)
    finally:
        # Also on an error or interrupt: everything recorded so far ends up in every report.
        store.finalize()
    return store.raw


def _run_parallel(
    pending: list[WorkUnit],
    chips: dict[tuple[int, int], Chip],
    config: CollectionConfig,
    workers: int,
    record: Callable[[int, WorkUnit, tuple[list[dict[str, Any]], dict[str, np.ndarray]]], None],
) -> None:
    """Run ``pending`` in worker processes and ``record`` each unit as soon as it finishes."""
    executor = ProcessPoolExecutor(max_workers=workers, mp_context=get_context("spawn"), initializer=_init_worker)
    try:
        futures = {
            executor.submit(run_work_unit, unit, chips[unit.num_modes, unit.chip_index], config): unit
            for unit in pending
        }
        index = 0
        remaining = set(futures)
        while remaining:
            finished, remaining = wait(remaining, return_when=FIRST_COMPLETED)
            for future in finished:
                index += 1
                record(index, futures[future], future.result())
    finally:
        # On an error or interrupt, drop queued units instead of finishing them.
        executor.shutdown(wait=True, cancel_futures=True)
