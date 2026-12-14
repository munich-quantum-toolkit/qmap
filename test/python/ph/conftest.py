# Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
# Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
# All rights reserved.
#
# SPDX-License-Identifier: MIT
#
# Licensed under the MIT License

"""Pytest configuration and shared fixtures for the mqt.qmap.ph test suite."""

from __future__ import annotations

import pytest


@pytest.fixture
def ideal_bs_chip4():
    """Return ideal 50/50 beam-splitter reflectivities for a 4-mode chip."""
    # chip_size=4: MZIs per layer [2, 1, 2, 1] -> 6 MZIs -> 12 in/out reflectivities.
    return [0.5] * 12


@pytest.fixture
def nonideal_bs_chip4():
    """Return a hand-crafted non-ideal BS list for a 4-mode chip.

    Layout: ``[in0, out0, in1, out1, ...]`` - 6 MZIs x 2 values = 12 entries.
    Values are chosen so that each MZI pair is unique, making wrong pairings
    detectable in tests.
    """
    return [0.40, 0.60, 0.30, 0.70, 0.45, 0.55, 0.35, 0.65, 0.48, 0.52, 0.42, 0.58]


@pytest.fixture
def ones_transmissions_chip4():
    """Return all-ones transmission list for a 4-mode chip."""
    return [1.0, 1.0, 1.0, 1.0]
