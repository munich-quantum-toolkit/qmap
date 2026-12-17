# Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
# Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
# All rights reserved.
#
# SPDX-License-Identifier: MIT
#
# Licensed under the MIT License

"""MQT QMAP photonics subcircuit compiler.

Route individual photons through an MZI mesh and optimize the chip phases
for a target unitary. Install the compiler with ``pip install "mqt.qmap[photonics]"``.
"""

from __future__ import annotations

from importlib import import_module
from typing import TYPE_CHECKING

if TYPE_CHECKING:
    from .subcircuit_compilation import CompilationResult, OptimizationConfig, compile_subcircuit

__all__ = ["CompilationResult", "OptimizationConfig", "compile_subcircuit"]


def __getattr__(name: str) -> object:
    """Load the compiler on demand so the mesh utilities work without PyTorch."""
    if name not in __all__:
        msg = f"module {__name__!r} has no attribute {name!r}"
        raise AttributeError(msg)
    return getattr(import_module(".subcircuit_compilation", __name__), name)


def __dir__() -> list[str]:
    return __all__
