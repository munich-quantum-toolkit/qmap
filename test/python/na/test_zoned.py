# Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
# Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
# All rights reserved.
#
# SPDX-License-Identifier: MIT
#
# Licensed under the MIT License

"""Test MQT QMAP's Zoned Neutral Atom Compiler."""

from __future__ import annotations

from pathlib import Path

import pytest
from mqt.core import load
from qiskit import QuantumCircuit

from mqt.qmap.na.zoned import RoutingAwareCompiler, ZonedNeutralAtomArchitecture

# get the circuit directory of the project
circ_dir = Path(__file__).resolve().parent.parent.parent / "na" / "zoned" / "circuits"
# make list of contained .qasm files
circuits = list(circ_dir.glob("*.qasm"))

architecture_specification = """{
    "name": "compiler_architecture",
    "storage_zones": [{
        "zone_id": 0,
        "slms": [{"id": 0, "site_separation": [3, 3], "r": 20, "c": 20, "location": [0, 0]}],
        "offset": [0, 0],
        "dimension": [60, 60]
    }],
    "entanglement_zones": [{
        "zone_id": 0,
        "slms": [
            {"id": 1, "site_separation": [12, 10], "r": 4, "c": 4, "location": [5, 70]},
            {"id": 2, "site_separation": [12, 10], "r": 4, "c": 4, "location": [7, 70]}
        ],
        "offset": [5, 70],
        "dimension": [50, 40]
    }],
    "aods":[{"id": 0, "site_separation": 2, "r": 20, "c": 20}],
    "rydberg_range": [[[5, 70], [55, 110]]]
}"""


def test_global_rotation_zone() -> None:
    """Compile a global Y rotation and export its bounds across both storage arrays."""
    architecture = ZonedNeutralAtomArchitecture.from_json_file(
        str(circ_dir.parent / "architectures" / "two_storage_arrays.json")
    )
    program = RoutingAwareCompiler(architecture).compile(load(circ_dir / "small.qasm"))
    assert "@+ ry 3.14159 global" in program.splitlines()
    assert "zone global {\n    from: (2, 4)\n    to: (26, 14)\n}" in architecture.to_namachine_string()


@pytest.fixture
def compiler() -> RoutingAwareCompiler:
    """Return an MQT QMAP's Zoned Neutral Atom Compiler initialized with the above architecture and settings."""
    architecture = ZonedNeutralAtomArchitecture.from_json_string(architecture_specification)
    return RoutingAwareCompiler(architecture, window_min_width=4, window_ratio=1.5, deepening_factor=0.6)


@pytest.mark.parametrize("circuit_filename", circuits)
def test_na_routing_aware_compiler(compiler: RoutingAwareCompiler, circuit_filename: str) -> None:
    """Test the MQT QMAP's Zoned Neutral Atom Compiler."""
    qc = load(circuit_filename)
    result = compiler.compile(qc)
    assert result is not None
    stats = compiler.stats()
    assert "totalTime" in stats
    assert stats["totalTime"] > 0


def test_global_hadamard(compiler: RoutingAwareCompiler) -> None:
    """Apply the Hadamard from a Qiskit custom gate to every atom."""
    gates = QuantumCircuit(5)
    gates.h(range(5))
    circuit = QuantumCircuit(5)
    circuit.append(gates.to_gate(), range(5))

    output = compiler.compile(load(circuit))
    for qubit in range(5):
        assert output.count(f"1.57080 0.00000 3.14159 atom{qubit}\n") == 1
