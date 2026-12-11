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


@pytest.mark.parametrize(("n", "custom"), [(5, True), (5, False), (1, True)])
def test_global_hadamard(n: int, custom: bool) -> None:
    """Apply a Qiskit broadcast or custom Hadamard gate to every atom."""
    architecture_path = circ_dir.parent / "architectures" / "native_gates.json"
    architecture = ZonedNeutralAtomArchitecture.from_json_file(str(architecture_path))
    compiler = RoutingAwareCompiler(architecture)
    circuit = QuantumCircuit(n)
    circuit.h(range(n))
    if custom:
        gate = circuit.to_gate()
        circuit = QuantumCircuit(n)
        circuit.append(gate, range(n))

    output = compiler.compile(load(circuit))
    for qubit in range(n):
        assert output.count(f"1.57080 0.00000 3.14159 atom{qubit}\n") == 1


def test_exported_gate_zones() -> None:
    """CZ and global RY targets match the export for a nonzero entanglement zone ID."""
    architecture = ZonedNeutralAtomArchitecture.from_json_file(
        str(circ_dir.parent / "architectures" / "two_storage_arrays.json")
    )
    rotation = QuantumCircuit(4)
    rotation.ry(0.5, range(4))
    circuit = QuantumCircuit(4)
    circuit.cz(0, 1)
    circuit.append(rotation.to_gate(), range(4))
    circuit.cz(0, 2)

    program = RoutingAwareCompiler(architecture).compile(load(circuit))
    gates = [line for line in program.splitlines() if line.startswith(("@+ cz ", "@+ ry "))]
    assert gates == ["@+ cz zone_cz0", "@+ ry 0.50000 global", "@+ cz zone_cz0"]
    machine = architecture.to_namachine_string()
    assert "zone zone_cz0 {\n    from: (1, 24)\n    to: (21, 28)\n}" in machine
    assert "zone global {\n    from: (2, 4)\n    to: (29, 36)\n}" in machine
