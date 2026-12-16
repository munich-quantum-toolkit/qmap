# Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
# Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
# All rights reserved.
#
# SPDX-License-Identifier: MIT
#
# Licensed under the MIT License

"""Test MQT QMAP's Zoned Neutral Atom Compiler."""

from __future__ import annotations

from math import pi
from pathlib import Path

import pytest
from mqt.core import load
from qiskit import QuantumCircuit
from qiskit.circuit.library import UGate
from qiskit.quantum_info import Operator

from mqt.qmap.na.zoned import RoutingAgnosticCompiler, RoutingAwareCompiler, ZonedNeutralAtomArchitecture

architectures = Path(__file__).resolve().parents[2] / "na" / "zoned" / "architectures"


@pytest.fixture
def compiler() -> RoutingAwareCompiler:
    """Create a compiler without a native gate declaration."""
    architecture = ZonedNeutralAtomArchitecture.from_json_string(
        (architectures / "two_storage_arrays.json").read_text(encoding="utf-8")
    )
    return RoutingAwareCompiler(architecture, window_min_width=4, window_ratio=1.5, deepening_factor=0.6)


def test_namachine_bindings(tmp_path: Path) -> None:
    """Pass both factory results to the compiler and read its Python return values."""
    source = ZonedNeutralAtomArchitecture.from_json_file(str(architectures / "native_gates.json"))
    path = tmp_path / "machine.namachine"
    source.to_namachine_file(str(path))
    circuit = load(QuantumCircuit(1))
    for arch in (
        ZonedNeutralAtomArchitecture.from_namachine_file(filename=str(path)),
        ZonedNeutralAtomArchitecture.from_namachine_string(machine=source.to_namachine_string()),
    ):
        compiler = RoutingAgnosticCompiler(arch)
        assert isinstance(compiler.compile(circuit), str)
        assert "totalTime" in compiler.stats()

    with pytest.raises(ValueError, match="Cannot open machine file"):
        ZonedNeutralAtomArchitecture.from_namachine_file(str(tmp_path / "missing.namachine"))


@pytest.fixture
def native_compiler() -> RoutingAwareCompiler:
    """Create a compiler with a native gate declaration."""
    architecture_path = architectures / "native_gates.json"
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


def test_wrapped_global_ry(compiler: RoutingAwareCompiler) -> None:
    """Import a Qiskit rotation layer wrapped as a gate between two CZ gates."""
    rotation = QuantumCircuit(4)
    rotation.ry(0.5, range(4))
    circuit = QuantumCircuit(4)
    circuit.cz(0, 1)
    circuit.append(rotation.to_gate(), range(4))
    circuit.cz(0, 2)

    gates = [line for line in compiler.compile(load(circuit)).splitlines() if line.startswith(("@+ cz ", "@+ ry "))]
    assert gates == ["@+ cz zone_cz0", "@+ ry 0.50000 global", "@+ cz zone_cz0"]


@pytest.mark.parametrize("compiler_type", [RoutingAgnosticCompiler, RoutingAwareCompiler])
def test_supplied_initial_placement(compiler_type: type[RoutingAgnosticCompiler | RoutingAwareCompiler]) -> None:
    """The binding keeps the architecture alive and forwards site triples in qubit order."""
    path = architectures / "two_storage_arrays.json"
    compiler = compiler_type.from_json_string(ZonedNeutralAtomArchitecture.from_json_file(str(path)), "{}")
    qc = load(QuantumCircuit(2))
    automatic = compiler.compile(qc, initial_placement=None)
    program = compiler.compile(qc, initial_placement=[(1, 1, 0), (3, 0, 1)])
    assert {"atom (18.000, 6.000) atom0", "atom (17.000, 26.000) atom1"} <= set(program.splitlines())
    assert compiler.compile(qc) == automatic

    machine = ZonedNeutralAtomArchitecture.from_json_file(str(path)).to_namachine_string()
    imported = compiler_type(ZonedNeutralAtomArchitecture.from_namachine_string(machine))
    assert imported.compile(qc, initial_placement=[(1, 1, 0), (3, 0, 1)]) == program


@pytest.mark.parametrize(
    ("sites", "message"),
    [([], "got 0"), ([(0, -1, 0)], "three nonnegative integers")],
)
def test_invalid_initial_placement(
    compiler: RoutingAwareCompiler, sites: list[tuple[int, int, int]], message: str
) -> None:
    """An empty sequence supplies zero sites, and trap indices must be nonnegative."""
    with pytest.raises(ValueError, match=message):
        compiler.compile(load(QuantumCircuit(1)), initial_placement=sites)
