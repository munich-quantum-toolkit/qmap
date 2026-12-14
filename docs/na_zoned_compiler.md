---
file_format: mystnb
kernelspec:
  name: python3
mystnb:
  number_source_lines: true
---

```{code-cell} ipython3
:tags: [remove-cell]
%config InlineBackend.figure_formats = ['svg']
```

# Zoned Neutral Atom Compiler

Successful quantum computation requires advanced software, especially compilers
that optimize quantum algorithms for hardware execution. Zoned neutral atom
architectures execute operations in designated spatially separated zones. The
zones facilitate higher coherence times and overall fidelity of the quantum
computation. However, the zones also require the rearrangement of atoms during
the quantum computation. MQT QMAP provides two tools to compile a quantum
circuit to target-specific instructions for zoned quantum computing
architectures based on neutral atoms:

- a reuse-aware compiler based on {cite:p}`linReuseAwareCompilationZoned2025`,
  and
- a routing-aware compiler based on {cite:p}`stadeRoutingAwarePlacement2025`.

:::{note}
The second, i.e., routing-aware compiler also implements the reuse-aware
compilation approach. Specifically, it exchanges the placement component of the
reuse-aware compiler with a routing-aware placer. Hence, in the following, the
first compiler is referred to as the _routing-agnostic compiler_ and the second
one as the _routing-aware compiler_.
:::

## Example: GHZ State on Neutral Atom Architecture

In this example, we will demonstrate how to use the zoned neutral atom compiler
to generate a sequence of target-specific instructions for a quantum circuit.
For this purpose, we employ a circuit that prepares a
Greenberger-Horne-Zeilinger (GHZ) state of 8 qubits. Compared to the usual GHZ
circuit that applies the CX-gates in a chain, this circuit applies the CX-gates
in a tree-like manner. First, it brings one qubit into maximal superposition and
then applies the first CX-gate as usual. Afterward, it applies two CX-gates in
parallel controlled on the qubits already in superposition instead of applying
them serially.

```{code-cell} ipython3
from qiskit import QuantumCircuit
from numpy import pi

qc = QuantumCircuit(8)
qc.h(0)
qc.cx(0, 4)
qc.cx(0, 2)
qc.cx(4, 6)
qc.cx(0, 1)
qc.cx(2, 3)
qc.cx(4, 5)
qc.cx(6, 7)

qc.draw(output="mpl")
```

This circuit is not compatible with the native gate set of the zoned neutral
atom architecture that consists of global ry-gates, local rz-gates, and
controlled z-gates. The following circuit is equivalent to the previous one but
decomposes the circuit into the native gate set of the zoned neutral atom
architecture.

The optional `native_gates` field below makes both compilers check the input
before scheduling. Use the lowercase gate names in the imported MQT Core
circuit. For example, Qiskit's `p(pi/4)` becomes `t` on import. Within
`native_gates`, omitting `global`, `local` or `cz` disables that category.

You can write a global rotation as `qc.ry(theta, range(n))` on `n` qubits.
Consecutive operations must apply the same gate with the same angles to each
qubit exactly once. A barrier or another operation ends the run. If a gate is
both global and local, the compilers group complete broadcasts and keep the
remaining gates local.

The declaration controls which gates the compilers accept. The generated program
uses global Y rotations for global Y and RY gates and local RZ or U3
instructions for other single-qubit gates.

```{code-cell} ipython3
from qiskit import QuantumCircuit
from numpy import pi

def global_ry(theta, num_qubits):
    """:returns: a global ry gate"""
    qc = QuantumCircuit(num_qubits)
    qc.ry(theta, range(num_qubits))
    return qc.to_gate(label = f"Ry({theta:.3f})")


qc = QuantumCircuit(8)
qc.append(global_ry(-pi/4, 8), range(8))
qc.z(range(8))
qc.append(global_ry(pi/4, 8), range(8))
qc.cz(0, 4)
qc.append(global_ry(-pi/4, 8), range(8))
qc.z(4)
qc.append(global_ry(pi/4, 8), range(8))
qc.cz(0, 2)
qc.cz(4, 6)
qc.append(global_ry(-pi/4, 8), range(8))
qc.z([2, 6])
qc.append(global_ry(pi/4, 8), range(8))
qc.cz(0, 1)
qc.cz(2, 3)
qc.cz(4, 5)
qc.cz(6, 7)
qc.append(global_ry(-pi/4, 8), range(8))
qc.z([1,3,5,7])
qc.append(global_ry(pi/4, 8), range(8))

qc.draw(output="mpl")
```

On the considered architecture, the single-qubit gates, i.e., the global ry and
local rz-gates can be executed everywhere. However, the controlled z-gates can
only be executed between nearby atoms in the so-called entanglement zone. This
entanglement zone is spatially separated from the storage zone, where all atoms
not involved in a cz-gate are stored.

```{image} images/zones.pdf
:alt: Zoned Neutral Atom Architecture
:width: 80%
:align: center
```

Both compilers take a `ZonedNeutralAtomArchitecture`. Load a JSON specification
as shown below, or load a zoned `.namachine` export with
`from_namachine_file(filename)` or `from_namachine_string(machine)`.

```{code-cell} ipython3
from mqt.qmap.na.zoned import ZonedNeutralAtomArchitecture

arch = ZonedNeutralAtomArchitecture.from_json_string("""{
  "name": "Architecture with one entanglement and one storage zone",
  "native_gates": {"global": ["ry"], "local": ["rz", "z"], "cz": true},
  "operation_duration": {"rydberg_gate": 0.36, "single_qubit_gate": 52, "atom_transfer": 15},
  "operation_fidelity": {"rydberg_gate": 0.995, "single_qubit_gate": 0.9997, "atom_transfer": 0.999},
  "qubit_spec": {"T": 1.5e6},
  "storage_zones": [{
    "zone_id": 0,
    "slms": [{"id": 0, "site_separation": [3, 3], "r": 20, "c": 100, "location": [0, 0]}],
    "offset": [0, 0],
    "dimension": [297, 57]
  }],
  "entanglement_zones": [{
    "zone_id": 0,
    "slms": [
      {"id": 1, "site_separation": [12, 10], "r": 7, "c": 20, "location": [35, 67]},
      {"id": 2, "site_separation": [12, 10], "r": 7, "c": 20, "location": [37, 67]}
    ],
    "offset": [35, 67],
    "dimension": [230, 60]
  }],
  "aods": [{"id": 0, "site_separation": 2, "r": 100, "c": 100}],
  "rydberg_range": [[[30, 62], [270, 132]]]
}""")
```

Both compilers fill the storage arrays in the order given in `storage_zones` and
`slms`. They place qubits in index order, from left to right in each row. If the
first storage array starts at a smaller y-coordinate than the first entanglement
array, placement starts at the last row of each array. Otherwise, it starts at
row zero.

Omit `initial_placement` to use this filling order. If automatic placement needs
more sites than storage provides, compilation raises `ValueError` with both
counts.

All traps must have distinct coordinates. The two arrays in each entanglement
zone must have the same number of rows and columns. Traps at matching indices
form a pair. When the architecture supports CZ, each pair must lie in a common
Rydberg range. Keep storage traps outside all Rydberg ranges, including their
boundaries.

Create either compiler with the architecture.

```{code-cell} ipython3
from mqt.qmap.na.zoned import RoutingAgnosticCompiler, RoutingAwareCompiler

compiler = RoutingAwareCompiler(arch)
# or if you want to use the routing-agnostic compiler:
# compiler = RoutingAgnosticCompiler(arch)
```

The compiler returns a `.naviz` program. Export its matching machine with
`arch.to_namachine_file(filename)` and follow the
[playback instructions](#mqt-naviz-playback).

```{code-cell} ipython3
from mqt.core import load

circ = load(qc)
code = compiler.compile(circ)
print(code)
```

To supply storage or entanglement traps, pass a list of `(slm_id, row, column)`
tuples. Entry `q` gives the starting trap for qubit `q`. Each nonnegative
integer ID must identify one array. Rows and columns start at zero, and each
atom needs a distinct position. Here, qubits 0 and 4 start in paired
entanglement traps for the first CZ. The other six start in storage.

```{code-cell} ipython3
sites = [
    (1, 0, 0), (0, 0, 1), (0, 0, 2), (0, 0, 3),
    (2, 0, 0), (0, 0, 5), (0, 0, 6), (0, 0, 7),
]
code = compiler.compile(circ, initial_placement=sites)
```

Each CZ layer needs enough storage traps for its idle atoms. Atoms can return to
another storage array or finish in entanglement traps. To exchange atoms in a
cycle of occupied traps, the compilers use one vacant trap on any array.

```{note}
The A* placer checks the number of queued nodes after each expansion. By
default, it stops with an error if the queue holds 10 million or more nodes. Set
`max_nodes` in the `RoutingAwareCompiler` constructor to change this limit.
```

Above, we have used the default settings for the compiler. However, the
different stages of the compiler can also be configured, e.g., the deepening
factor of the A\*-placer:

```{code-cell} ipython3
compiler = RoutingAwareCompiler(arch, deepening_factor = 0.6)

circ = load(qc)
code = compiler.compile(circ)
print(code)
```

## MQT NAViz playback

The {download}`four-atom machine <examples/na/four_atoms.namachine>` has four
storage traps and one pair of entanglement traps. From the `docs` directory,
compile three CZ gates and save the program next to the machine:

```{code-cell} ipython3
from pathlib import Path
from mqt.core.ir import QuantumComputation
from mqt.qmap.na.zoned import RoutingAgnosticCompiler, ZonedNeutralAtomArchitecture

path = Path("examples/na/four_atoms.namachine")
machine = ZonedNeutralAtomArchitecture.from_namachine_file(str(path))
circuit = QuantumComputation(4)
for partner in (1, 2, 3):
    circuit.cz(0, partner)
program = RoutingAgnosticCompiler(machine).compile(circuit)
_ = path.with_suffix(".naviz").write_text(program, encoding="utf-8")
```

In an MQT NAViz development build containing
[PR #698](https://github.com/munich-quantum-toolkit/naviz/pull/698), open
`four_atoms.namachine` with **Machines → Open**, then `four_atoms.naviz` with
**File → Open**. Atom 0 stays in the CZ zone while atoms 1, 2 and 3 take turns
on the other trap. To shift storage by 4 µm, change the four trap positions at
y = 8 from x = 16, 24, 32, 40 to x = 20, 28, 36, 44. Rerun the example and
reopen both files. The starting positions shift and the CZ partners stay the
same.

### Editing a machine file

MQT QMAP reads each `trap<ID>_<row>_<column>` as a site in a rectangular array.
Each array needs a unique ID, zero-based indices, and uniform spacing along each
axis in nonnegative integer coordinates (µm). The numbered `zone_cz0`,
`zone_cz1`, … rectangles supply the Rydberg ranges. If an edit changes the outer
bounds, update `global` to cover all arrays, including one pitch beyond the last
site on each axis.

Keep the `// mqt-qmap-v1` comment. It preserves array order and pairing,
entanglement zone IDs, pitch along single-site axes, the native gate policy,
AODs and any declared calibration. The `time`, `movement` and `distance` blocks
must retain their playback values. Missing calibration stays unspecified. An
unsupported file raises `ValueError` in Python or `std::invalid_argument` in
C++. For an older export, re-export the original JSON architecture.
