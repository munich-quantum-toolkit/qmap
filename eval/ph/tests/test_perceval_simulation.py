# Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
# Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
# All rights reserved.
#
# SPDX-License-Identifier: MIT
#
# Licensed under the MIT License

"""Tests for the Perceval-simulation helpers (``eval/ph/perceval_simulation.py``)."""

from __future__ import annotations

import pytest

pcvl = pytest.importorskip("perceval")

from perceval_simulation import convert_input_ports, light_distribution_metrics


class TestConvertInputPorts:
    """Tests for convert_input_ports (index list -> Perceval occupancy vector)."""

    @staticmethod
    def test_first_mode_active() -> None:
        """Test that active port 0 on a 4-mode chip gives [1, 0, 0, 0]."""
        # input_ports=[0] on a 4-mode chip: mode 0 gets photon, mode 1 skipped
        result = convert_input_ports([0], chip_dim=4)
        assert result == [1, 0, 0, 0]

    @staticmethod
    def test_third_mode_active() -> None:
        """Test that active port 2 on a 4-mode chip gives [0, 0, 1, 0]."""
        # input_ports=[2]: mode 2 gets photon, mode 3 skipped
        result = convert_input_ports([2], chip_dim=4)
        assert result == [0, 0, 1, 0]

    @staticmethod
    def test_no_active_modes() -> None:
        """Test that no active ports yields an all-zero vector."""
        result = convert_input_ports([], chip_dim=4)
        assert result == [0, 0, 0, 0]

    @staticmethod
    def test_total_length_matches_chip_dim() -> None:
        """Test that the result length equals chip_dim."""
        result = convert_input_ports([0], chip_dim=6)
        assert len(result) == 6


class TestLightDistributionMetrics:
    """Tests for light_distribution_metrics (light leaving through non-target ports)."""

    @staticmethod
    def test_hand_computed_example() -> None:
        """One photon: 0.6 detected in the target, 0.2 detected outside behind a 50 % output, 0.2 lost."""
        raw = {
            pcvl.BasicState([1, 0, 0, 0]): 0.6,
            pcvl.BasicState([0, 0, 1, 0]): 0.2,
            pcvl.BasicState([0, 0, 0, 0]): 0.2,
        }
        metrics = light_distribution_metrics(raw, [0, 1], 1, output_transmissions=[1.0, 1.0, 0.5, 1.0])
        # Leaving the chip: 0.6 on mode 0 and 0.2 / 0.5 = 0.4 on mode 2.
        assert metrics["light_leakage"] == pytest.approx(0.4)
        assert metrics["detected_light_leakage"] == pytest.approx(0.2)
        assert metrics["photon_loss"] == pytest.approx(0.2)

    @staticmethod
    def test_no_leakage_when_all_light_in_target() -> None:
        """Two photons that always land in the target window give zero leakage."""
        raw = {pcvl.BasicState([1, 1, 0, 0]): 0.7, pcvl.BasicState([2, 0, 0, 0]): 0.3}
        metrics = light_distribution_metrics(raw, [0, 1], 2)
        assert metrics["light_leakage"] == pytest.approx(0.0)
        assert metrics["detected_light_leakage"] == pytest.approx(0.0)
        assert metrics["photon_loss"] == pytest.approx(0.0)
