# Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
# Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
# All rights reserved.
#
# SPDX-License-Identifier: MIT
#
# Licensed under the MIT License

"""Tests for the checkpointed data collection (``data_collection`` and ``results``).

Sweeps use a 4-mode chip with a 2-dimensional target and few optimizer
iterations so that each work unit runs in well under a second.
"""

from __future__ import annotations

import dataclasses
import json

import numpy as np
import pytest

pd = pytest.importorskip("pandas")
pytest.importorskip("perceval")

import torch
from data_collection import CollectionConfig, Setup, build_valid_setups, collect, generate_chip
from evaluation import compute_ideal_distribution, simulate_placement
from results import (
    CHIPS_FILE,
    CONFIG_FILE,
    RAW_FILE,
    REPORT_FILE,
    SUMMARY_FILE,
    SUMMARY_PER_CHIP_FILE,
    UNIT_KEY_COLUMNS,
    load_unit_arrays,
)

from mqt.qmap.ph.subcircuit_compilation import OptimizationConfig

METRIC_COLUMNS = [
    "proposed_coincidence_rate",
    "baseline_coincidence_rate",
    "proposed_tvd",
    "baseline_tvd",
    "proposed_light_leakage",
    "baseline_light_leakage",
    "proposed_photon_loss",
    "baseline_photon_loss",
    "proposed_fidelity_loss",
    "baseline_fidelity_loss",
]


def _config(**overrides) -> CollectionConfig:
    base = {
        "setups": (Setup(4, 2),),
        "phase_errors": (0.0, 0.03),
        "num_chips": 2,
        "num_unitaries": 2,
        "repeats_per_unitary": 1,
        "base_seed": 3,
        "optimization": OptimizationConfig(max_iterations=30),
    }
    base.update(overrides)
    return CollectionConfig(**base)


def _run(config: CollectionConfig, run_dir) -> tuple[pd.DataFrame, list[str]]:
    lines: list[str] = []
    raw = collect(config, run_dir, log=lines.append)
    return raw, lines


class TestBuildValidSetups:
    """Tests for build_valid_setups."""

    @staticmethod
    def test_filters_invalid_combinations() -> None:
        """Test that odd dimensions and targets larger than the chip are excluded."""
        assert build_valid_setups([4], [6]) == []
        assert build_valid_setups([5], [2]) == []
        assert build_valid_setups([4], [3]) == []

    @staticmethod
    def test_cartesian_product_of_valid_inputs() -> None:
        """Test that all valid (num_modes, target_dim) pairs are produced."""
        setups = build_valid_setups([4, 6], [2, 4])
        assert setups == [Setup(4, 2), Setup(4, 4), Setup(6, 2), Setup(6, 4)]


class TestCollectionConfig:
    """Tests for CollectionConfig validation and serialization."""

    @staticmethod
    @pytest.mark.parametrize(
        "overrides",
        [
            {"setups": ()},
            {"phase_errors": ()},
            {"phase_errors": (0.0, 0.0)},
            {"num_chips": 0},
            {"num_unitaries": 0},
            {"repeats_per_unitary": 0},
            {"base_seed": -1},
            {"transmission_low": 1.5},
        ],
    )
    def test_rejects_invalid_values(overrides) -> None:
        """Test that empty or out-of-range sweep dimensions are rejected."""
        with pytest.raises(ValueError, match=r"must"):
            _config(**overrides)

    @staticmethod
    def test_dict_round_trip() -> None:
        """Test that to_dict/from_dict reproduce the configuration."""
        config = _config(setups=(Setup(4, 2), Setup(6, 2)))
        assert CollectionConfig.from_dict(json.loads(json.dumps(config.to_dict()))) == config

    @staticmethod
    def test_work_units_cover_every_chip_first() -> None:
        """Test that the unit order visits every chip and setup before the next unitary."""
        units = _config(setups=(Setup(4, 2), Setup(6, 2)), num_chips=3).work_units()
        assert len(units) == 2 * 3 * 2 * 1
        first_unitary = units[:6]
        assert {u.unitary_index for u in first_unitary} == {0}
        assert {(u.num_modes, u.chip_index) for u in first_unitary} == {(n, c) for n in (4, 6) for c in range(3)}


class TestGenerateChip:
    """Tests for the virtual chip sampling."""

    @staticmethod
    def test_deterministic_and_distinct() -> None:
        """Test that a chip is reproducible and different chips differ."""
        config = _config()
        assert generate_chip(8, 0, config) == generate_chip(8, 0, config)
        chip_a, chip_b = generate_chip(8, 0, config), generate_chip(8, 1, config)
        assert chip_a.input_transmissions != chip_b.input_transmissions
        assert chip_a.beam_splitter_reflectivities != chip_b.beam_splitter_reflectivities

    @staticmethod
    def test_transmission_model() -> None:
        """Test that transmissions lie in [low, 1] with the best mode normalized to 1."""
        chip = generate_chip(16, 0, _config(transmission_low=0.8))
        for transmissions in (chip.input_transmissions, chip.output_transmissions):
            assert len(transmissions) == 16
            assert max(transmissions) == pytest.approx(1.0)
            assert min(transmissions) >= 0.8 - 1e-12

    @staticmethod
    def test_lossless_and_ideal() -> None:
        """Test that disabled losses give all-ones and ideal beam splitters give 0.5."""
        chip = generate_chip(
            8, 0, _config(consider_input_losses=False, consider_output_losses=False, ideal_beam_splitters=True)
        )
        assert chip.input_transmissions == [1.0] * 8
        assert chip.output_transmissions == [1.0] * 8
        assert chip.beam_splitter_reflectivities == [0.5] * (8 * 7)


class TestCollect:
    """End-to-end tests of collect() and the run-directory files."""

    @staticmethod
    def test_writes_raw_rows_and_reports(tmp_path) -> None:
        """Test that every (unit, phase error) is stored and all report files are written."""
        config = _config()
        raw, _ = _run(config, tmp_path)

        assert len(raw) == 2 * 2 * 1 * 2  # chips x unitaries x repeats x phase errors
        stored = pd.read_csv(tmp_path / RAW_FILE)
        assert len(stored) == len(raw)
        assert stored[METRIC_COLUMNS].notna().all().all()
        assert ((stored["proposed_coincidence_rate"] >= 0) & (stored["proposed_coincidence_rate"] <= 1)).all()
        for column in ("proposed_light_leakage", "baseline_light_leakage", "proposed_photon_loss"):
            assert stored[column].between(-1e-9, 1 + 1e-9).all(), column
        assert np.allclose(
            stored["coincidence_rate_gain"],
            stored["proposed_coincidence_rate"] - stored["baseline_coincidence_rate"],
        )

        summary = pd.read_csv(tmp_path / SUMMARY_FILE)
        assert list(summary["phase_error"]) == [0.0, 0.03]
        assert (summary["n_runs"] == 4).all()
        assert (summary["n_chips"] == 2).all()
        per_chip = pd.read_csv(tmp_path / SUMMARY_PER_CHIP_FILE)
        assert len(per_chip) == 2 * 2  # chips x phase errors

        report = (tmp_path / REPORT_FILE).read_text()
        assert "complete — 4/4 work units" in report
        assert "### 4 modes, target 2" in report

        meta = json.loads((tmp_path / CONFIG_FILE).read_text())
        assert CollectionConfig.from_dict(meta["config"]) == config
        assert len(json.loads((tmp_path / CHIPS_FILE).read_text())) == 2

    @staticmethod
    def test_compilation_shared_across_phase_errors(tmp_path) -> None:
        """Test that each unit is compiled once: compile results are equal at every phase error."""
        raw, _ = _run(_config(), tmp_path)
        per_unit = raw.groupby(["chip_index", "unitary_index"])
        for column in ("proposed_fidelity_loss", "proposed_compile_time_s", "proposed_output_ports"):
            assert (per_unit[column].nunique() == 1).all()

    @staticmethod
    def test_resume_after_interruption(tmp_path) -> None:
        """Test that an interrupted run keeps finished units and resumes with the rest."""
        config = _config()
        reference, _ = _run(config, tmp_path / "reference")

        calls = 0

        def crash_after_two(_line: str) -> None:
            nonlocal calls
            calls += 1
            if calls == 3:  # line 1 is the header, lines 2 and 3 are finished units
                raise KeyboardInterrupt

        with pytest.raises(KeyboardInterrupt):
            collect(config, tmp_path / "run", log=crash_after_two)
        assert len(pd.read_csv(tmp_path / "run" / RAW_FILE)) == 2 * 2
        assert "in progress — 2/4" in (tmp_path / "run" / REPORT_FILE).read_text()

        resumed, lines = _run(config, tmp_path / "run")
        assert "2 already complete, 2 to run" in lines[0]
        pd.testing.assert_frame_equal(resumed[METRIC_COLUMNS], reference[METRIC_COLUMNS])

    @staticmethod
    def test_rerun_computes_nothing(tmp_path) -> None:
        """Test that rerunning a complete run does not recompute anything."""
        config = _config()
        _run(config, tmp_path)
        before = (tmp_path / RAW_FILE).read_text()
        _, lines = _run(config, tmp_path)
        assert "0 to run" in lines[0]
        assert len(lines) == 1
        assert (tmp_path / RAW_FILE).read_text() == before

    @staticmethod
    def test_growing_the_sweep_only_runs_new_units(tmp_path) -> None:
        """Test that more chips and an extra phase error only compute what is missing."""
        small, _ = _run(_config(), tmp_path)
        grown, lines = _run(_config(num_chips=3, phase_errors=(0.0, 0.03, 0.06)), tmp_path)

        # 3 chips x 2 unitaries; old units lack the new phase error, so all 6 are (re)run.
        assert "6 work units, 0 already complete, 6 to run" in lines[0]
        assert len(grown) == 3 * 2 * 3
        merged = small.merge(grown, on=["chip_index", "unitary_index", "repeat", "phase_error"], suffixes=("", "_new"))
        assert len(merged) == len(small)
        for column in METRIC_COLUMNS:
            assert np.allclose(merged[column], merged[f"{column}_new"])

        _, lines = _run(_config(num_chips=4, phase_errors=(0.0, 0.03, 0.06)), tmp_path)
        assert "8 work units, 6 already complete, 2 to run" in lines[0]

    @staticmethod
    def test_rows_without_new_metrics_are_recomputed(tmp_path) -> None:
        """Test that rows from an older version lacking a metric are recomputed on resume."""
        config = _config()
        reference, _ = _run(config, tmp_path)
        old = reference.drop(columns=["proposed_light_leakage", "baseline_light_leakage"])
        old.to_csv(tmp_path / RAW_FILE, index=False)

        resumed, lines = _run(config, tmp_path)
        assert "0 already complete, 4 to run" in lines[0]
        pd.testing.assert_frame_equal(resumed[METRIC_COLUMNS], reference[METRIC_COLUMNS])

    @staticmethod
    def test_incompatible_config_is_rejected(tmp_path) -> None:
        """Test that a run directory cannot be resumed with a different seed or optimizer."""
        _run(_config(), tmp_path)
        with pytest.raises(ValueError, match="base_seed"):
            _run(_config(base_seed=4), tmp_path)
        with pytest.raises(ValueError, match="optimization"):
            _run(_config(optimization=dataclasses.replace(OptimizationConfig(), max_iterations=31)), tmp_path)

    @staticmethod
    def test_parallel_matches_serial(tmp_path) -> None:
        """Test that worker processes reproduce the serial results."""
        config = _config()
        serial, _ = _run(config, tmp_path / "serial")
        parallel = collect(config, tmp_path / "parallel", workers=2, log=lambda _line: None)
        assert np.allclose(serial[METRIC_COLUMNS], parallel[METRIC_COLUMNS], atol=1e-6)


def test_stored_unit_arrays_reproduce_raw_results(tmp_path) -> None:
    """Simulating the stored phases with the stored noise reproduces every raw row."""
    config = _config(setups=(Setup(6, 2), Setup(6, 4)), phase_errors=(0.0, 0.03))
    raw, _ = _run(config, tmp_path / "run")
    chips = {(c["num_modes"], c["chip_index"]): c for c in json.loads((tmp_path / "run" / CHIPS_FILE).read_text())}

    for key, rows in raw.groupby(UNIT_KEY_COLUMNS):
        arrays = load_unit_arrays(tmp_path / "run", key)
        chip = chips[key[0], key[2]]
        ideal = compute_ideal_distribution(torch.as_tensor(arrays["target_unitary"]))
        for row in rows.itertuples():
            for strategy in ("proposed", "baseline"):
                noisy = arrays[f"{strategy}_phases"] + row.phase_error * arrays[f"{strategy}_noise"]
                result = simulate_placement(
                    torch.as_tensor(noisy),
                    arrays[f"{strategy}_input_ports"].tolist(),
                    arrays[f"{strategy}_output_ports"].tolist(),
                    chip["beam_splitter_reflectivities"],
                    chip["input_transmissions"],
                    chip["output_transmissions"],
                    ideal,
                    phase_error=0.0,
                )
                assert result["coincidence_rate"] == pytest.approx(
                    getattr(row, f"{strategy}_coincidence_rate"), abs=1e-7
                )
                assert result["tvd"] == pytest.approx(getattr(row, f"{strategy}_tvd"), abs=1e-7)
        assert str(arrays["proposed_input_ports"].tolist()) == rows["proposed_input_ports"].iloc[0]
