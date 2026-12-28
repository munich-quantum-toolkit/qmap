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

Both compilers take a
{py:class}`~mqt.qmap.na.zoned.ZonedNeutralAtomArchitecture`. MQT QMAP and MQT
NAViz read the same architecture file. Use
{py:meth}`~mqt.qmap.na.zoned.ZonedNeutralAtomArchitecture.from_file` to load a
file or {py:meth}`~mqt.qmap.na.zoned.ZonedNeutralAtomArchitecture.from_string`
to load a JSON string. The
{download}`JSON Schema <../json/na/architecture.schema.json>` describes the file
format.

```{code-cell} ipython3
from mqt.qmap.na.zoned import ZonedNeutralAtomArchitecture

arch = ZonedNeutralAtomArchitecture.from_string("""{
  "version": 1,
  "name": "Architecture with one entanglement and one storage zone",
  "native_gates": {"global": ["ry"], "local": ["rz", "z"], "cz": true},
  "storage": [
    {"id": 0, "origin": [0, 0], "rows": 20, "columns": 100, "spacing": [3, 3]}
  ],
  "array_pairs": [{
    "id": 0,
    "arrays": [
      {"id": 1, "origin": [35, 67], "rows": 7, "columns": 20, "spacing": [12, 10]},
      {"id": 2, "origin": [37, 67], "rows": 7, "columns": 20, "spacing": [12, 10]}
    ]
  }],
  "zones": [{"id": "zone_cz0", "role": "cz", "from": [30, 62], "to": [270, 132]}],
  "aods": [{"id": 0, "spacing": 2, "rows": 100, "columns": 100}],
  "movement": {"max_speed": 30},
  "time": {"load": 1, "store": 1, "ry": 1, "rz": 1, "cz": 1, "unit": "us"},
  "distance": {"interaction": 5, "unit": "um"}
}""")
```

Both compilers fill the arrays in `storage` in declaration order. They place
qubits in index order, from left to right in each row. If the first storage
array starts at a smaller y-coordinate than the first entanglement array,
placement starts at the last row of each array. Otherwise, it starts at row
zero.

Omit `initial_placement` to use this filling order. If automatic placement needs
more sites than storage provides, compilation raises `ValueError` with both
counts.

Each trap must have a distinct position. In each entry of `array_pairs`, the
arrays must have the same number of rows and columns. Traps at matching row and
column indices form a CZ pair. Keep storage traps outside all CZ zones.

Create either compiler with the architecture.

```{code-cell} ipython3
from mqt.qmap.na.zoned import RoutingAgnosticCompiler, RoutingAwareCompiler

compiler = RoutingAwareCompiler(arch)
# or if you want to use the routing-agnostic compiler:
# compiler = RoutingAgnosticCompiler(arch)
```

The compiler returns a `.naviz` program. To
[play the program in MQT NAViz](https://mqt.readthedocs.io/projects/naviz/stable/usage.html),
open it together with the architecture file you used for compilation. If you
loaded the architecture from a string, first save it with
{py:meth}`~mqt.qmap.na.zoned.ZonedNeutralAtomArchitecture.to_file`.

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

If a CZ pulse would couple atoms from different gates, both compilers try other
trap pairs. If the conflict remains, they split the layer into separate pulses.
Each pulse needs enough storage traps for its idle atoms. Atoms can return to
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

## Compile from an architecture file

The four-atom example starts in storage and uses one pair of entanglement traps.
Move the storage array by changing its `origin` and rerun the example to see the
new starting positions.

```{code-cell} ipython3
from pathlib import Path
from mqt.core.ir import QuantumComputation

path = Path("../test/na/zoned/architectures/four_atoms.json")
architecture = ZonedNeutralAtomArchitecture.from_file(str(path))
circuit = QuantumComputation(4)
for partner in (1, 2, 3):
    circuit.cz(0, partner)
program = RoutingAgnosticCompiler(architecture).compile(circuit)
_ = Path("four_atoms.naviz").write_text(program, encoding="utf-8")
```

The zoned compilers in MQT QMAP require arrays. Describe storage arrays in
`storage` and pairs of entanglement arrays in `array_pairs`. MQT NAViz can also
display individual traps.

MQT QMAP reads the arrays in declaration order. Give array origins and spacings
in whole micrometers. Coordinates must be nonnegative and spacings must be
positive. Arrays and AODs require IDs that are unique within each group.
Array-pair IDs are optional and must be unique when supplied.

CZ instructions use the names of zones with `"role": "cz"`. A zone can cover
several array pairs. When the architecture supports CZ, both traps of each CZ
pair must lie in the same zone and within the interaction radius of each other.
During a pulse, atoms from different pairs must be farther apart than the
interaction radius. MQT NAViz derives the `global` rotation zone from the array
bounds.

The `movement`, `time`, and `distance` fields set the playback speed, operation
times, and interaction radius. Use micrometers and microseconds. The optional
`operation_duration`, `operation_fidelity`, and `qubit_spec` fields describe
hardware calibration independently of playback.
