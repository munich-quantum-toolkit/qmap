# Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
# Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
# All rights reserved.
#
# SPDX-License-Identifier: MIT
#
# Licensed under the MIT License

"""Test MQT QMAP's Zoned Neutral Atom Compiler."""

from __future__ import annotations

import json
from math import pi
from pathlib import Path

import pytest
from mqt.core import load
from qiskit import QuantumCircuit
from qiskit.circuit.library import UGate
from qiskit.quantum_info import Operator

from mqt.qmap.na.zoned import RoutingAgnosticCompiler, RoutingAwareCompiler, ZonedNeutralAtomArchitecture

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


@pytest.fixture
def native_compiler() -> RoutingAwareCompiler:
    """Create a compiler with a native gate declaration."""
    architecture_path = circ_dir.parent / "architectures" / "native_gates.json"
    architecture = ZonedNeutralAtomArchitecture.from_json_file(str(architecture_path))
    return RoutingAwareCompiler(architecture)


@pytest.mark.parametrize(
    ("n", "custom", "declared"), [(5, True, False), (5, True, True), (5, False, True), (1, True, True)]
)
def test_global_hadamard(
    n: int, custom: bool, declared: bool, compiler: RoutingAwareCompiler, native_compiler: RoutingAwareCompiler
) -> None:
    """Apply a Qiskit broadcast or custom Hadamard gate to every atom."""
    circuit = QuantumCircuit(n)
    circuit.h(range(n))
    if custom:
        gate = circuit.to_gate()
        circuit = QuantumCircuit(n)
        circuit.append(gate, range(n))

    output = (native_compiler if declared else compiler).compile(load(circuit))
    for qubit in range(n):
        assert output.count(f"1.57080 0.00000 3.14159 atom{qubit}\n") == 1


@pytest.mark.parametrize("phi", [-pi / 2, pi / 2], ids=["v", "vdg"])
def test_wrapped_rotation(phi: float, native_compiler: RoutingAwareCompiler) -> None:
    """Check the direction of a wrapped square root of X against its input unitary."""
    rotation = QuantumCircuit(1)
    rotation.u(pi / 2, phi, -phi, 0)
    circuit = QuantumCircuit(2)
    circuit.append(rotation.to_gate(), [0])
    output = native_compiler.compile(load(circuit))
    _, gate, theta, angle, lam, target = output.splitlines()[-1].split()
    assert (gate, target) == ("u", "atom0")
    emitted = UGate(float(theta), float(angle), float(lam))
    assert Operator(emitted).equiv(Operator(rotation), atol=1e-5)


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


@pytest.mark.parametrize("compiler_type", [RoutingAgnosticCompiler, RoutingAwareCompiler])
def test_supplied_initial_placement(compiler_type: type[RoutingAgnosticCompiler | RoutingAwareCompiler]) -> None:
    """Compile the same CZ from different starting sites on the same compiler."""
    spec = json.loads((circ_dir.parent / "architectures" / "two_storage_arrays.json").read_text())
    spec["storage_zones"][0]["slms"][1]["id"] = 17
    arch = ZonedNeutralAtomArchitecture.from_json_string(json.dumps(spec))
    compiler = compiler_type(arch)
    circuit = QuantumCircuit(2)
    circuit.cz(0, 1)
    qc = load(circuit)

    automatic = compiler.compile(qc)
    sites = [(17, 1, 0), (0, 0, 3)]
    for filling, coordinates in [
        (sites, ["18.000, 6.000", "11.000, 8.000"]),
        (sites[::-1], ["11.000, 8.000", "18.000, 6.000"]),
    ]:
        program = compiler.compile(qc, initial_placement=filling)
        assert {line for line in program.splitlines() if line.startswith("atom ")} == {
            f"atom ({xy}) atom{qubit}" for qubit, xy in enumerate(coordinates)
        }
        assert "@+ cz zone_cz0" in program.splitlines()
    assert compiler.compile(qc).splitlines()[:2] == automatic.splitlines()[:2]


@pytest.mark.parametrize(
    ("sites", "message"),
    [
        ([], "requires 2 sites, got 0"),
        ([(0, 0, 0)], "requires 2 sites, got 1"),
        ([(0, 0, 0), (0, 0, 1), (0, 0, 2)], "requires 2 sites, got 3"),
        ([(0, 0, 0), (99, 0, 0)], "Unknown SLM ID 99"),
        ([(0, 0, 0), (0, -1, 0)], "three nonnegative integers"),
        ([(0, 0, 0), (0, 2, 0)], "outside SLM 0"),
        ([(0, 0, 0), (1, 0, 2)], "outside SLM 1"),
        ([(0, 0, 0), (0, 0, 0)], "Multiple qubits occupy"),
        ([(0, 0, 0), (2, 0, 0)], "entanglement zone"),
    ],
)
def test_invalid_initial_placement(sites: list[tuple[int, int, int]], message: str) -> None:
    """Reject invalid fillings before routing."""
    arch = ZonedNeutralAtomArchitecture.from_json_file(
        str(circ_dir.parent / "architectures" / "two_storage_arrays.json")
    )
    compiler = RoutingAwareCompiler(arch)
    with pytest.raises(ValueError, match=message):
        compiler.compile(load(QuantumCircuit(2)), initial_placement=sites)


def test_ambiguous_slm_id() -> None:
    """Only supplied addresses need an unambiguous SLM ID."""
    spec = json.loads((circ_dir.parent / "architectures" / "two_storage_arrays.json").read_text())
    spec["entanglement_zones"][0]["slms"][0]["id"] = 1
    arch = ZonedNeutralAtomArchitecture.from_json_string(json.dumps(spec))
    compiler = RoutingAwareCompiler(arch)
    qc = load(QuantumCircuit(1))
    with pytest.raises(ValueError, match="Ambiguous SLM ID 1"):
        compiler.compile(qc, initial_placement=[(1, 0, 0)])
    assert "atom (2.000, 8.000) atom0" in compiler.compile(qc, initial_placement=[(0, 0, 0)])
    assert "atom (2.000, 11.000) atom0" in compiler.compile(qc)
