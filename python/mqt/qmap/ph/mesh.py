# Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
# Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
# All rights reserved.
#
# SPDX-License-Identifier: MIT
#
# Licensed under the MIT License

"""Pairing rule for the staggered MZI mesh."""

from __future__ import annotations


def mzi_top_modes(num_modes: int, layer: int) -> range:
    """Return the upper mode of each MZI in a layer, in beam-splitter order.

    Args:
        num_modes: Number of spatial modes.
        layer: Zero-based physical layer index.

    Returns:
        Upper modes of adjacent pairs. Odd layers leave the edge modes uncoupled.
    """
    return range(layer % 2, num_modes - 1, 2)


def mzi_top_mode(num_modes: int, layer: int, mode: int) -> int | None:
    """Return the upper mode of the MZI that acts on a mode in a layer.

    Args:
        num_modes: Number of spatial modes.
        layer: Zero-based physical layer index.
        mode: Spatial mode index.

    Returns:
        Upper mode of the MZI, or ``None`` for an uncoupled edge mode.
    """
    tops = mzi_top_modes(num_modes, layer)
    top = mode if mode in tops else mode - 1
    return top if top in tops else None
