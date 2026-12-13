# Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
# Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
# All rights reserved.
#
# SPDX-License-Identifier: MIT
#
# Licensed under the MIT License

"""Checkpointed result storage and human-readable reports for a data-collection run.

A run directory contains:

* ``config.json`` - the sweep configuration plus creation time and package versions.
* ``chips.json`` - every sampled virtual chip (reflectivities and transmissions).
* ``raw.csv`` - one row per (setup, chip, unitary, repeat, phase error); never aggregated.
* ``units/*.npz`` - per work unit, the target unitary, the compiled phases, ports and
  route of both strategies, and the drawn phase noise (see :func:`load_unit_arrays`).
* ``summary.csv`` - statistics per (num_modes, target_dim, phase_error).
* ``summary_per_chip.csv`` - statistics per (num_modes, target_dim, chip, phase_error).
* ``summary.md`` - the same numbers as readable tables, plus run progress.
* ``results.xlsx`` - overview, per-chip, raw, chip, and config sheets plus the plots.
* ``plots/*.png`` - the standard figures of :mod:`plots`.

The CSV and Markdown files are rewritten atomically after every finished work
unit, so the directory always holds a consistent snapshot that extends the
previous one. The Excel file and the plots are slower to produce and are
refreshed at most once per ``full_report_interval_s`` and when a run ends.
"""

from __future__ import annotations

import json
import math
import pathlib
import platform
import subprocess  # ruff: ignore[suspicious-subprocess-import] Records the Git commit of the run.
import time
from datetime import datetime
from importlib.metadata import PackageNotFoundError, version
from typing import TYPE_CHECKING, Any

import numpy as np
import pandas as pd
from openpyxl.drawing.image import Image
from openpyxl.utils import get_column_letter
from plots import standard_figures

if TYPE_CHECKING:
    import os
    from collections.abc import Iterable

    from data_collection import Chip, CollectionConfig, WorkUnit

CONFIG_FILE = "config.json"
CHIPS_FILE = "chips.json"
RAW_FILE = "raw.csv"
SUMMARY_FILE = "summary.csv"
SUMMARY_PER_CHIP_FILE = "summary_per_chip.csv"
REPORT_FILE = "summary.md"
EXCEL_FILE = "results.xlsx"
PLOTS_DIR = "plots"
UNITS_DIR = "units"

UNIT_KEY_COLUMNS = ["num_modes", "target_dim", "chip_index", "unitary_index", "repeat"]
ROW_KEY_COLUMNS = [*UNIT_KEY_COLUMNS, "phase_error"]
GROUP_COLUMNS = ["num_modes", "target_dim", "phase_error"]

# Metrics summarized as mean and standard deviation.
METRICS = [
    "proposed_coincidence_rate",
    "baseline_coincidence_rate",
    "coincidence_rate_gain",
    "proposed_tvd",
    "baseline_tvd",
    "tvd_difference",
    "proposed_light_leakage",
    "baseline_light_leakage",
    "light_leakage_difference",
    "proposed_detected_light_leakage",
    "baseline_detected_light_leakage",
    "proposed_photon_loss",
    "baseline_photon_loss",
    "proposed_fidelity_loss",
    "baseline_fidelity_loss",
    "proposed_compile_time_s",
    "baseline_compile_time_s",
]

# Changing any of these changes the result of an already computed unit, so a
# run directory cannot be resumed with different values.
_IDENTITY_FIELDS = (
    "base_seed",
    "consider_input_losses",
    "consider_output_losses",
    "ideal_beam_splitters",
    "transmission_low",
    "optimization",
)


def _atomic_write_text(path: pathlib.Path, text: str) -> None:
    """Write ``text`` so that readers never observe a partially written file."""
    tmp = path.with_name(path.name + ".tmp")
    tmp.write_text(text, encoding="utf-8")
    pathlib.Path(tmp).replace(path)


def _atomic_write_csv(path: pathlib.Path, df: pd.DataFrame) -> None:
    """Write ``df`` as CSV atomically."""
    _atomic_write_text(path, df.to_csv(index=False, float_format="%.8g"))


def package_versions() -> dict[str, str]:
    """Collect versions relevant for reproducing the run."""
    versions = {"python": platform.python_version()}
    for package in ("mqt-qmap", "torch", "perceval-quandela", "numpy", "rustworkx", "pandas"):
        try:
            versions[package] = version(package)
        except PackageNotFoundError:
            versions[package] = "not installed"
    try:
        commit = subprocess.run(
            ["git", "rev-parse", "--short", "HEAD"],  # ruff: ignore[start-process-with-partial-path]
            capture_output=True,
            text=True,
            check=True,
            cwd=pathlib.Path(__file__).parent,
        ).stdout.strip()
        dirty = subprocess.run(
            ["git", "status", "--porcelain", "--untracked-files=no"],  # ruff: ignore[start-process-with-partial-path]
            capture_output=True,
            text=True,
            check=True,
            cwd=pathlib.Path(__file__).parent,
        ).stdout.strip()
        versions["git_commit"] = commit + ("-dirty" if dirty else "")
    except (OSError, subprocess.CalledProcessError):
        versions["git_commit"] = "unknown"
    return versions


def unit_arrays_path(run_dir: str | os.PathLike[str], key: tuple[int, ...]) -> pathlib.Path:
    """Return the file holding the arrays of the work unit with ``key``."""
    return pathlib.Path(run_dir) / UNITS_DIR / ("unit_" + "_".join(str(k) for k in key) + ".npz")


def load_unit_arrays(run_dir: str | os.PathLike[str], key: tuple[int, ...]) -> dict[str, np.ndarray]:
    """Load the arrays stored for one work unit.

    Args:
        run_dir: Run directory.
        key: ``(num_modes, target_dim, chip_index, unitary_index, repeat)``.

    Returns:
        The arrays written by :func:`data_collection.run_work_unit`.
    """
    with np.load(unit_arrays_path(run_dir, key)) as data:
        return {name: data[name] for name in data.files}


def timestamp() -> str:
    """Return the current local time in ISO 8601 format with seconds."""
    return datetime.now().astimezone().isoformat(timespec="seconds")


class ResultStore:
    """Raw results of one run directory, checkpointed after every work unit.

    Opening an existing directory resumes it. The configuration may grow
    (setups, chips, unitaries, repeats, phase errors), but the fields that
    determine the outcome of a unit (seed, hardware model, optimizer settings)
    must match.

    Args:
        run_dir: Output directory; created if missing.
        config: Sweep configuration.
        chips: All virtual chips of the sweep.
        full_report_interval_s: Minimum seconds between refreshes of the
            Excel file and the plots during a run.

    Raises:
        ValueError: If ``run_dir`` holds a run with an incompatible configuration.
    """

    def __init__(
        self,
        run_dir: str | os.PathLike[str],
        config: CollectionConfig,
        chips: Iterable[Chip],
        full_report_interval_s: float = 60.0,
    ) -> None:
        """Open ``run_dir``, resume a compatible run in it, or start a new one."""
        self.run_dir = pathlib.Path(run_dir)
        self.full_report_interval_s = full_report_interval_s
        self._last_full_report = time.monotonic()
        self.run_dir.mkdir(parents=True, exist_ok=True)
        self.config = config

        config_path = self.run_dir / CONFIG_FILE
        new_config = config.to_dict()
        created = timestamp()
        if config_path.is_file():
            existing = json.loads(config_path.read_text(encoding="utf-8"))
            mismatched = [f for f in _IDENTITY_FIELDS if existing["config"].get(f) != new_config[f]]
            if mismatched:
                details = "; ".join(f"{f}: {existing['config'].get(f)!r} -> {new_config[f]!r}" for f in mismatched)
                msg = f"Cannot resume {self.run_dir}: the configuration changed ({details}). Use a new run directory."
                raise ValueError(msg)
            created = existing.get("created", created)
        meta = {"config": new_config, "created": created, "updated": timestamp(), "versions": package_versions()}
        _atomic_write_text(config_path, json.dumps(meta, indent=2) + "\n")

        chip_records = [
            {
                "num_modes": chip.num_modes,
                "chip_index": chip.chip_index,
                "seed": chip.seed,
                "input_transmissions": chip.input_transmissions,
                "output_transmissions": chip.output_transmissions,
                "beam_splitter_reflectivities": chip.beam_splitter_reflectivities,
            }
            for chip in chips
        ]
        _atomic_write_text(self.run_dir / CHIPS_FILE, json.dumps(chip_records, indent=1) + "\n")

        raw_path = self.run_dir / RAW_FILE
        self.raw = pd.read_csv(raw_path) if raw_path.is_file() else pd.DataFrame()
        self._complete = self._complete_units()

    def _complete_units(self) -> set[tuple[int, ...]]:
        """Return the keys of units that have every metric for every configured phase error.

        Rows written by an older version that lack a metric count as incomplete,
        so resuming recomputes them (all results are seeded, so the other
        metrics come out unchanged).
        """
        if self.raw.empty:
            return set()
        wanted = set(self.config.phase_errors)
        has_metrics = self.raw.reindex(columns=METRICS).notna().all(axis=1)
        complete = set()
        for key, group in self.raw[has_metrics].groupby(UNIT_KEY_COLUMNS):
            if wanted <= set(group["phase_error"]):
                complete.add(tuple(int(k) for k in key))
        return complete

    def is_complete(self, unit: WorkUnit) -> bool:
        """Return whether ``unit`` already has results for every configured phase error."""
        return unit.key() in self._complete

    def add(self, unit: WorkUnit, rows: list[dict[str, Any]], arrays: dict[str, np.ndarray] | None = None) -> None:
        """Record the rows of a finished unit and rewrite every output file.

        Existing rows of the same unit (e.g. from a run with fewer phase errors)
        are replaced.

        Args:
            unit: The finished work unit.
            rows: Its raw-table rows.
            arrays: Arrays to store in ``units/`` for reproducing the unit.
        """
        if arrays is not None:
            path = unit_arrays_path(self.run_dir, unit.key())
            path.parent.mkdir(exist_ok=True)
            tmp = path.with_name(path.stem + ".tmp.npz")
            np.savez_compressed(tmp, **arrays)
            tmp.replace(path)
        new = pd.DataFrame(rows)
        if not self.raw.empty:
            same_unit = np.all(
                [self.raw[col] == val for col, val in zip(UNIT_KEY_COLUMNS, unit.key(), strict=True)], axis=0
            )
            self.raw = pd.concat([self.raw[~same_unit], new], ignore_index=True)
        else:
            self.raw = new
        self.raw = self.raw.sort_values(ROW_KEY_COLUMNS, ignore_index=True)
        self._complete.add(unit.key())

        _atomic_write_csv(self.run_dir / RAW_FILE, self.raw)
        full = time.monotonic() - self._last_full_report >= self.full_report_interval_s
        write_reports(self.run_dir, full=full)
        if full:
            self._last_full_report = time.monotonic()

    def finalize(self) -> None:
        """Write all reports, including the Excel file and the plots."""
        write_reports(self.run_dir, full=True)
        self._last_full_report = time.monotonic()


def _load_run(run_dir: pathlib.Path) -> tuple[dict[str, Any], pd.DataFrame, pd.DataFrame]:
    """Load the metadata, chip descriptors, and raw table of a run directory."""
    meta = json.loads((run_dir / CONFIG_FILE).read_text(encoding="utf-8"))
    chip_records = json.loads((run_dir / CHIPS_FILE).read_text(encoding="utf-8"))
    chips = pd.DataFrame([
        {
            "num_modes": c["num_modes"],
            "chip_index": c["chip_index"],
            "mean_input_transmission": float(np.mean(c["input_transmissions"])),
            "mean_output_transmission": float(np.mean(c["output_transmissions"])),
            "mean_reflectivity": float(np.mean(c["beam_splitter_reflectivities"])),
        }
        for c in chip_records
    ])
    raw_path = run_dir / RAW_FILE
    raw = pd.read_csv(raw_path) if raw_path.is_file() else pd.DataFrame(columns=ROW_KEY_COLUMNS)
    # Rows from older versions may lack newer metrics; they show up as missing values.
    missing = [metric for metric in METRICS if metric not in raw.columns]
    return meta, chips, raw.reindex(columns=[*raw.columns, *missing])


def _planned_rows(raw: pd.DataFrame, config: dict[str, Any]) -> pd.DataFrame:
    """Restrict ``raw`` to the rows that belong to the configured sweep."""
    setups = {(s["num_modes"], s["target_dim"]) for s in config["setups"]}
    in_plan = (
        pd.Series(list(zip(raw["num_modes"], raw["target_dim"], strict=True)), index=raw.index).isin(setups)
        & (raw["chip_index"] < config["num_chips"])
        & (raw["unitary_index"] < config["num_unitaries"])
        & (raw["repeat"] < config["repeats_per_unitary"])
        & raw["phase_error"].isin(config["phase_errors"])
    )
    return raw[in_plan]


def summarize(raw: pd.DataFrame) -> pd.DataFrame:
    """Aggregate raw rows per ``(num_modes, target_dim, phase_error)``.

    Every metric gets ``*_mean`` and ``*_std`` (over all runs). In addition:

    * ``n_runs``, ``n_chips``, ``n_unitaries`` - sample sizes.
    * ``relative_coincidence_rate_gain`` - mean proposed CR / mean baseline CR - 1.
    * ``win_rate`` - share of runs where the proposed CR exceeds the baseline CR.
    * ``coincidence_rate_gain_min`` / ``_max`` - worst and best single run.
    * ``coincidence_rate_gain_chip_std`` - spread of the per-chip mean gains,
      i.e. how much the gain depends on the hardware realization.
    * ``chips_with_positive_gain`` - chips whose mean gain is positive.

    Args:
        raw: Raw rows as stored in ``raw.csv``.

    Returns:
        One row per group.
    """
    if raw.empty:
        return pd.DataFrame(columns=GROUP_COLUMNS)
    records = []
    for key, group in raw.groupby(GROUP_COLUMNS, sort=True):
        record: dict[str, Any] = dict(zip(GROUP_COLUMNS, key, strict=True))
        record["n_runs"] = len(group)
        record["n_chips"] = group["chip_index"].nunique()
        record["n_unitaries"] = group["unitary_index"].nunique()
        for metric in METRICS:
            record[f"{metric}_mean"] = group[metric].mean()
            record[f"{metric}_std"] = group[metric].std()
        record["relative_coincidence_rate_gain"] = (
            group["proposed_coincidence_rate"].mean() / group["baseline_coincidence_rate"].mean() - 1
        )
        record["win_rate"] = (group["coincidence_rate_gain"] > 0).mean()
        record["coincidence_rate_gain_min"] = group["coincidence_rate_gain"].min()
        record["coincidence_rate_gain_max"] = group["coincidence_rate_gain"].max()
        chip_gains = group.groupby("chip_index")["coincidence_rate_gain"].mean()
        record["coincidence_rate_gain_chip_std"] = chip_gains.std()
        record["chips_with_positive_gain"] = int((chip_gains > 0).sum())
        records.append(record)
    return pd.DataFrame(records)


def summarize_per_chip(raw: pd.DataFrame, chips: pd.DataFrame) -> pd.DataFrame:
    """Aggregate raw rows per ``(num_modes, target_dim, chip_index, phase_error)``.

    Args:
        raw: Raw rows as stored in ``raw.csv``.
        chips: Chip descriptors (mean transmissions and reflectivity).

    Returns:
        One row per chip and group with ``n_runs``, metric means, ``win_rate``,
        ``coincidence_rate_gain_min``, and the chip descriptors.
    """
    columns = ["num_modes", "target_dim", "chip_index", "phase_error"]
    if raw.empty:
        return pd.DataFrame(columns=columns)
    grouped = raw.groupby(columns, sort=True)
    df = grouped[METRICS].mean().add_suffix("_mean")
    df.insert(0, "n_runs", grouped.size())
    df["win_rate"] = grouped["coincidence_rate_gain"].apply(lambda g: (g > 0).mean())
    df["coincidence_rate_gain_min"] = grouped["coincidence_rate_gain"].min()
    df = df.reset_index()
    return df.merge(chips, on=["num_modes", "chip_index"], how="left")


def _fmt(value: float, digits: int = 4) -> str:
    return "-" if pd.isna(value) else f"{value:.{digits}f}"


def _pm(mean: float, std: float) -> str:
    return _fmt(mean) if pd.isna(std) else f"{_fmt(mean)} ± {_fmt(std)}"


def _table(header: list[str], rows: list[list[str]]) -> list[str]:
    lines = ["| " + " | ".join(header) + " |", "|" + "|".join("---:" for _ in header) + "|"]
    lines.extend("| " + " | ".join(row) + " |" for row in rows)
    return lines


def render_report(meta: dict[str, Any], chips: pd.DataFrame, raw: pd.DataFrame) -> str:
    """Render ``summary.md``.

    Args:
        meta: Contents of ``config.json``.
        chips: Chip descriptors.
        raw: Raw rows restricted to the configured sweep.

    Returns:
        Markdown text.
    """
    config = meta["config"]
    opt = config["optimization"]
    total_units = len(config["setups"]) * config["num_chips"] * config["num_unitaries"] * config["repeats_per_unitary"]
    done_units = 0
    if not raw.empty:
        counts = raw.groupby(UNIT_KEY_COLUMNS)["phase_error"].nunique()
        done_units = int((counts == len(config["phase_errors"])).sum())
    status = "complete" if done_units == total_units else "in progress"
    transmissions = f"Uniform({config['transmission_low']:g}, 1), best mode normalized to 1"

    lines = [
        f"# Evaluation run `{meta['run_name']}`",
        "",
        f"- **Status:** {status} — {done_units}/{total_units} work units ({100 * done_units / total_units:.1f} %)",
        f"- **Updated:** {timestamp()} (created {meta.get('created', '?')})",
        "- **Setups (modes x target):** " + ", ".join(f"{s['num_modes']}x{s['target_dim']}" for s in config["setups"]),
        (
            f"- **Per setup:** {config['num_chips']} chips x {config['num_unitaries']} unitaries x "
            f"{config['repeats_per_unitary']} repeats"
        ),
        f"- **Phase errors:** {', '.join(f'{p:g}' for p in config['phase_errors'])}",
        (
            f"- **Hardware:** input losses {'on' if config['consider_input_losses'] else 'off'}, "
            f"output losses {'on' if config['consider_output_losses'] else 'off'}, "
            f"{'ideal' if config['ideal_beam_splitters'] else 'statistical'} beam splitters, "
            f"transmissions ~ {transmissions}"
        ),
        f"- **Optimizer:** lr {opt['lr']:g}, max {opt['max_iterations']} iterations, threshold {opt['threshold']:g}",
        f"- **Seed:** {config['base_seed']} · **Code:** {meta.get('versions', {}).get('git_commit', '?')}",
        "",
        "## Overview",
        "",
        (
            "Mean ± std over all runs (chips x unitaries x repeats). CR = coincidence rate. "
            "*Gain* = proposed - baseline per run; *rel.* = mean proposed / mean baseline - 1; "
            "*wins* = share of runs with proposed CR > baseline CR; "
            "*chips +* = chips whose mean gain is positive. "
            "*Leakage* = share of the light leaving the chip through non-target output ports "
            "(output coupling losses undone)."
        ),
        "",
    ]
    summary = summarize(raw)
    if summary.empty:
        lines.append("_No results yet._")
        return "\n".join(lines) + "\n"

    rows = [
        [
            str(int(r.num_modes)),
            str(int(r.target_dim)),
            f"{r.phase_error:g}",
            str(int(r.n_runs)),
            _pm(r.proposed_coincidence_rate_mean, r.proposed_coincidence_rate_std),
            _pm(r.baseline_coincidence_rate_mean, r.baseline_coincidence_rate_std),
            _pm(r.coincidence_rate_gain_mean, r.coincidence_rate_gain_std),
            f"{100 * r.relative_coincidence_rate_gain:+.1f} %",
            f"{100 * r.win_rate:.0f} %",
            f"{int(r.chips_with_positive_gain)}/{int(r.n_chips)}",
            _pm(r.proposed_tvd_mean, r.proposed_tvd_std),
            _pm(r.baseline_tvd_mean, r.baseline_tvd_std),
            _pm(r.proposed_light_leakage_mean, r.proposed_light_leakage_std),
            _pm(r.baseline_light_leakage_mean, r.baseline_light_leakage_std),
        ]
        for r in summary.itertuples()
    ]
    lines += _table(
        [
            "Modes",
            "Target",
            "Phase err.",
            "Runs",
            "CR proposed",
            "CR baseline",
            "CR gain",
            "Rel.",
            "Wins",
            "Chips +",
            "TVD proposed",
            "TVD baseline",
            "Leakage proposed",
            "Leakage baseline",
        ],
        rows,
    )

    lines += [
        "",
        "## Compilation",
        "",
        "Mean ± std over all runs; independent of the phase error.",
        "",
    ]
    first_level = summary.groupby(["num_modes", "target_dim"], as_index=False).first()
    lines += _table(
        [
            "Modes",
            "Target",
            "Fidelity loss proposed",
            "Fidelity loss baseline",
            "Time proposed [s]",
            "Time baseline [s]",
        ],
        [
            [
                str(int(r.num_modes)),
                str(int(r.target_dim)),
                f"{r.proposed_fidelity_loss_mean:.2e}",
                f"{r.baseline_fidelity_loss_mean:.2e}",
                _pm(r.proposed_compile_time_s_mean, r.proposed_compile_time_s_std),
                _pm(r.baseline_compile_time_s_mean, r.baseline_compile_time_s_std),
            ]
            for r in first_level.itertuples()
        ],
    )

    lines += [
        "",
        "## Per chip",
        "",
        (
            "Coincidence rates and leakage averaged over unitaries, repeats, and phase errors. "
            "*Worst gain* is the smallest single-run gain on that chip. "
            "Per-phase-error values are in `summary_per_chip.csv`."
        ),
    ]
    per_chip = raw.groupby(["num_modes", "target_dim", "chip_index"], as_index=False).agg(
        runs=("coincidence_rate_gain", "size"),
        proposed=("proposed_coincidence_rate", "mean"),
        baseline=("baseline_coincidence_rate", "mean"),
        gain=("coincidence_rate_gain", "mean"),
        worst=("coincidence_rate_gain", "min"),
        wins=("coincidence_rate_gain", lambda g: (g > 0).mean()),
        leakage_proposed=("proposed_light_leakage", "mean"),
        leakage_baseline=("baseline_light_leakage", "mean"),
    )
    per_chip = per_chip.merge(chips, on=["num_modes", "chip_index"], how="left")
    for (num_modes, target_dim), group in per_chip.groupby(["num_modes", "target_dim"]):
        lines += ["", f"### {num_modes} modes, target {target_dim}", ""]
        lines += _table(
            [
                "Chip",
                "Mean T in",
                "Mean T out",
                "Runs",
                "CR proposed",
                "CR baseline",
                "CR gain",
                "Worst gain",
                "Wins",
                "Leakage proposed",
                "Leakage baseline",
            ],
            [
                [
                    str(int(r.chip_index)),
                    _fmt(r.mean_input_transmission, 3),
                    _fmt(r.mean_output_transmission, 3),
                    str(int(r.runs)),
                    _fmt(r.proposed),
                    _fmt(r.baseline),
                    f"{r.gain:+.4f}",
                    f"{r.worst:+.4f}",
                    f"{100 * r.wins:.0f} %",
                    _fmt(r.leakage_proposed),
                    _fmt(r.leakage_baseline),
                ]
                for r in group.itertuples()
            ],
        )
    lines += [
        "",
        "## Plots",
        "",
        "Refreshed at most once a minute during a run and when it ends; also embedded in `results.xlsx`.",
        "",
        "![Coincidence rate](plots/coincidence_rate.png)",
        "",
        "![TVD](plots/tvd.png)",
        "",
        "![Light leakage](plots/light_leakage.png)",
        "",
        "![Gain per chip](plots/gain_per_chip.png)",
    ]
    return "\n".join(lines) + "\n"


_OVERVIEW_COLUMNS = {
    "num_modes": "Modes",
    "target_dim": "Target",
    "phase_error": "Phase error",
    "n_runs": "Runs",
    "n_chips": "Chips",
    "proposed_coincidence_rate_mean": "CR proposed",
    "proposed_coincidence_rate_std": "CR proposed std",
    "baseline_coincidence_rate_mean": "CR baseline",
    "baseline_coincidence_rate_std": "CR baseline std",
    "coincidence_rate_gain_mean": "CR gain",
    "coincidence_rate_gain_std": "CR gain std",
    "relative_coincidence_rate_gain": "CR gain relative",
    "win_rate": "Win rate",
    "chips_with_positive_gain": "Chips with positive gain",
    "coincidence_rate_gain_chip_std": "CR gain std across chips",
    "proposed_tvd_mean": "TVD proposed",
    "proposed_tvd_std": "TVD proposed std",
    "baseline_tvd_mean": "TVD baseline",
    "baseline_tvd_std": "TVD baseline std",
    "proposed_light_leakage_mean": "Light leakage proposed",
    "proposed_light_leakage_std": "Light leakage proposed std",
    "baseline_light_leakage_mean": "Light leakage baseline",
    "baseline_light_leakage_std": "Light leakage baseline std",
    "proposed_photon_loss_mean": "Photon loss proposed",
    "baseline_photon_loss_mean": "Photon loss baseline",
}


def _flatten(prefix: str, value: object) -> list[tuple[str, object]]:
    """Flatten nested config dictionaries into ``(dotted.key, value)`` pairs."""
    if isinstance(value, dict):
        return [pair for key, sub in value.items() for pair in _flatten(f"{prefix}.{key}" if prefix else key, sub)]
    if isinstance(value, list):
        return [(prefix, json.dumps(value))]
    return [(prefix, value)]


def _write_excel(
    path: pathlib.Path,
    meta: dict[str, Any],
    summary: pd.DataFrame,
    per_chip: pd.DataFrame,
    raw: pd.DataFrame,
    chips: pd.DataFrame,
    plot_files: list[pathlib.Path],
) -> None:
    """Write the Excel workbook atomically."""
    overview = summary.reindex(columns=list(_OVERVIEW_COLUMNS)).rename(columns=_OVERVIEW_COLUMNS)
    config = pd.DataFrame(_flatten("", meta), columns=["Key", "Value"])
    sheets = {
        "Overview": overview,
        "Per chip": per_chip,
        "Summary (all columns)": summary,
        "Raw": raw,
        "Chips": chips,
        "Config": config,
    }
    tmp = path.with_name(path.name + ".tmp")
    with pd.ExcelWriter(tmp, engine="openpyxl") as writer:
        for name, df in sheets.items():
            df.to_excel(writer, sheet_name=name, index=False)
            sheet = writer.sheets[name]
            sheet.freeze_panes = "A2"
            for idx, column in enumerate(df.columns, start=1):
                width = (
                    max(len(str(column)), *(len(str(v)) for v in df[column].head(50))) if len(df) else len(str(column))
                )
                sheet.column_dimensions[get_column_letter(idx)].width = min(max(width + 2, 8), 40)
                if df[column].dtype.kind == "f":
                    for (cell,) in sheet.iter_rows(min_row=2, min_col=idx, max_col=idx):
                        cell.number_format = "0.0000"
        plots = writer.book.create_sheet("Plots")
        row = 1
        for plot_file in plot_files:
            image = Image(str(plot_file))
            plots.add_image(image, f"A{row}")
            row += math.ceil(image.height / 20) + 2
    pathlib.Path(tmp).replace(path)


def write_reports(run_dir: str | os.PathLike[str], full: bool = True) -> None:
    """(Re)write the summaries, the Markdown report and, if ``full``, the plots and the Excel file.

    Only rows belonging to the sweep in ``config.json`` are summarized;
    ``raw.csv`` keeps everything ever computed in the directory.

    Args:
        run_dir: Run directory.
        full: Also refresh ``plots/`` and ``results.xlsx``.
    """
    run_dir = pathlib.Path(run_dir)
    meta, chips, raw = _load_run(run_dir)
    meta["run_name"] = run_dir.name
    raw = _planned_rows(raw, meta["config"])
    summary = summarize(raw)
    per_chip = summarize_per_chip(raw, chips)
    _atomic_write_csv(run_dir / SUMMARY_FILE, summary)
    _atomic_write_csv(run_dir / SUMMARY_PER_CHIP_FILE, per_chip)
    _atomic_write_text(run_dir / REPORT_FILE, render_report(meta, chips, raw))
    if not full or raw.empty:
        return

    plots_dir = run_dir / PLOTS_DIR
    plots_dir.mkdir(exist_ok=True)
    plot_files = []
    for stem, figure in standard_figures(summary, raw).items():
        plot_file = plots_dir / f"{stem}.png"
        tmp = plots_dir / f"{stem}.tmp.png"
        figure.savefig(tmp, dpi=110)
        pathlib.Path(tmp).replace(plot_file)
        plot_files.append(plot_file)
    _write_excel(run_dir / EXCEL_FILE, meta, summary, per_chip, raw, chips, plot_files)
