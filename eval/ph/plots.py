# Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
# Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
# All rights reserved.
#
# SPDX-License-Identifier: MIT
#
# Licensed under the MIT License

"""Standard figures of a data-collection run.

Every function takes the tables produced by :mod:`results` and returns a
:class:`matplotlib.figure.Figure` built without ``pyplot``, so the figures can be
saved from worker code and displayed inline in a notebook alike.
"""

from __future__ import annotations

import math
from typing import TYPE_CHECKING

from matplotlib.figure import Figure

if TYPE_CHECKING:
    import pandas as pd
    from matplotlib.axes import Axes

PROPOSED_COLOR = "#2a78d6"
BASELINE_COLOR = "#eb6834"
SURFACE = "#fcfcfb"
TEXT = "#0b0b0b"
TEXT_MUTED = "#52514e"
GRID = "#e4e3df"
RUN_DOT = "#a3a29c"


def _facets(n: int, width: float = 4.2, height: float = 3.2) -> tuple[Figure, list[Axes]]:
    """Create a figure with ``n`` panels, at most four per row."""
    cols = min(n, 4)
    rows = math.ceil(n / cols)
    fig = Figure(figsize=(width * cols, height * rows + 0.6), facecolor=SURFACE, layout="constrained")
    axes = fig.subplots(rows, cols, squeeze=False).ravel().tolist()
    for ax in axes[n:]:
        ax.set_visible(False)
    for ax in axes[:n]:
        ax.set_facecolor(SURFACE)
        ax.grid(axis="y", color=GRID, linewidth=0.8)
        ax.set_axisbelow(True)
        for side in ("top", "right"):
            ax.spines[side].set_visible(False)
        for side in ("left", "bottom"):
            ax.spines[side].set_color(GRID)
        ax.tick_params(colors=TEXT_MUTED, labelsize=9)
    return fig, axes[:n]


def _title(ax: Axes, num_modes: int, target_dim: int) -> None:
    ax.set_title(f"{num_modes} modes, target {target_dim}", color=TEXT, fontsize=11, loc="left")


def _metric_vs_phase_error(summary: pd.DataFrame, metric: str, ylabel: str, title: str) -> Figure:
    """Plot proposed vs. baseline ``metric`` (mean ± std band) over the phase error, one panel per setup."""
    setups = list(summary.groupby(["num_modes", "target_dim"]))
    fig, axes = _facets(max(len(setups), 1))
    fig.suptitle(title, color=TEXT, fontsize=13, x=0.01, ha="left")
    for ax, ((num_modes, target_dim), setup_rows) in zip(axes, setups, strict=False):
        group = setup_rows.sort_values("phase_error")
        x = group["phase_error"]
        for prefix, label, color in (
            ("proposed", "Proposed", PROPOSED_COLOR),
            ("baseline", "Baseline", BASELINE_COLOR),
        ):
            mean = group[f"{prefix}_{metric}_mean"]
            std = group[f"{prefix}_{metric}_std"].fillna(0.0)
            ax.fill_between(x, mean - std, mean + std, color=color, alpha=0.15, linewidth=0)
            ax.plot(x, mean, color=color, linewidth=2, marker="o", markersize=6, label=label)
            ax.annotate(
                label,
                (x.iloc[-1], mean.iloc[-1]),
                xytext=(6, 0),
                textcoords="offset points",
                va="center",
                fontsize=9,
                color=TEXT_MUTED,
            )
        ax.set_xlabel("Phase error [rad]", color=TEXT_MUTED, fontsize=9)
        ax.set_ylabel(ylabel, color=TEXT_MUTED, fontsize=9)
        ax.set_xticks(list(x))
        ax.margins(x=0.2)
        _title(ax, num_modes, target_dim)
    if setups:
        axes[0].legend(frameon=False, fontsize=9, labelcolor=TEXT_MUTED, loc="best")
    return fig


def plot_coincidence_rate(summary: pd.DataFrame) -> Figure:
    """Coincidence rate of proposed and baseline over the phase error (mean ± std over all runs)."""
    return _metric_vs_phase_error(
        summary, "coincidence_rate", "Coincidence rate", "Coincidence rate (mean ± std over chips, unitaries, repeats)"
    )


def plot_tvd(summary: pd.DataFrame) -> Figure:
    """TVD of proposed and baseline over the phase error (mean ± std over all runs)."""
    return _metric_vs_phase_error(summary, "tvd", "TVD", "Total variation distance (mean ± std over all runs)")


def plot_light_leakage(summary: pd.DataFrame) -> Figure:
    """Share of the light leaving the chip through non-target ports over the phase error."""
    return _metric_vs_phase_error(
        summary,
        "light_leakage",
        "Light leakage",
        "Light leakage into non-target output ports (mean ± std over all runs)",
    )


def plot_gain_per_chip(raw: pd.DataFrame) -> Figure:
    """Coincidence-rate gain per chip: bar = chip mean, dots = single runs (all phase errors)."""
    setups = list(raw.groupby(["num_modes", "target_dim"]))
    fig, axes = _facets(max(len(setups), 1))
    fig.suptitle(
        "Coincidence-rate gain (proposed - baseline) per chip — bar: mean, dots: single runs",
        color=TEXT,
        fontsize=13,
        x=0.01,
        ha="left",
    )
    for ax, ((num_modes, target_dim), group) in zip(axes, setups, strict=False):
        chip_means = group.groupby("chip_index")["coincidence_rate_gain"].mean()
        ax.bar(chip_means.index, chip_means.to_numpy(), width=0.6, color=PROPOSED_COLOR, edgecolor=SURFACE, linewidth=2)
        ax.scatter(
            group["chip_index"],
            group["coincidence_rate_gain"],
            s=14,
            color=RUN_DOT,
            edgecolors=SURFACE,
            linewidths=0.8,
            zorder=3,
        )
        ax.axhline(0.0, color=TEXT_MUTED, linewidth=1)
        ax.set_xticks(list(chip_means.index))
        ax.set_xlabel("Chip", color=TEXT_MUTED, fontsize=9)
        ax.set_ylabel("CR gain", color=TEXT_MUTED, fontsize=9)
        _title(ax, num_modes, target_dim)
    return fig


def standard_figures(summary: pd.DataFrame, raw: pd.DataFrame) -> dict[str, Figure]:
    """Return the standard figures keyed by file stem."""
    return {
        "coincidence_rate": plot_coincidence_rate(summary),
        "tvd": plot_tvd(summary),
        "light_leakage": plot_light_leakage(summary),
        "gain_per_chip": plot_gain_per_chip(raw),
    }
