<!-- Entries in each category are sorted by merge time, with the latest PRs appearing first. -->

# Changelog

All notable changes to this project will be documented in this file.

The format is based on a mixture of [Keep a Changelog] and [Common Changelog].
This project adheres to [Semantic Versioning], with the exception that minor
releases may include breaking changes.

## [Unreleased]

### Added

- ✨ Return the optimal output phases of the photonic subcircuit compiler
  ([#1284]) ([**@tobi-forster**], [**@burgholzer**])
- ✨ Allow both zoned compilers to start each qubit in a storage or entanglement
  trap ([#1271], [#1282]) ([**@denialhaag**], [**@burgholzer**])
- ✨ Allow zoned architectures to declare global and local single-qubit gates
  and CZ ([#1272]) ([**@denialhaag**], [**@burgholzer**])
- ✨ Support R rotations in both zoned compilers with or without a native gate
  declaration ([#1272]) ([**@denialhaag**], [**@burgholzer**])
- 👷 Enable testing on Python 3.15 ([#1236]) ([**@denialhaag**])

### Changed

- 💥 Rename the hybrid mapper's architecture and scheduler headers to
  `HybridNeutralAtomArchitecture.hpp` and `HybridNeutralAtomScheduler.hpp`
  ([#1294]) ([**@denialhaag**])
- 💥 Rename `NeutralAtomArchitecture::loadJson` to `loadJSON` ([#1294])
  ([**@denialhaag**])
- 💥 Split the hybrid mapper's MQT NAViz export into separate methods for the
  program and the architecture file ([#1294]) ([**@denialhaag**])
- ⚡️ Combine consecutive atom moves between loads and stores in both zoned
  compilers ([#1305]) ([**@burgholzer**])
- ⚡️ Group parallel atom moves without building conflict graphs ([#1304])
  ([**@burgholzer**])
- ⚡️ Speed up routing-agnostic placement by matching only candidate sites
  ([#1303]) ([**@burgholzer**])
- ⚡️ Speed up routing-aware placement by sharing search state and reusing
  movement costs ([#1302]) ([**@burgholzer**])
- ⚡️ Check zoned architectures without materializing every trap ([#1286])
  ([**@burgholzer**])
- 💥 Use one JSON architecture file for zoned compilation and MQT NAViz playback
  ([#1283], [#1286]) ([**@denialhaag**], [**@burgholzer**])
- 🐛 Require distinct trap positions, matching dimensions for paired arrays, and
  valid CZ zone coverage when loading a zoned architecture ([#1282])
  ([**@denialhaag**], [**@burgholzer**])
- 💥 Change the first argument of the C++ `place` and `synthesize` methods from
  a qubit count to a `Placement` ([#1271]) ([**@denialhaag**],
  [**@burgholzer**])
- 💥 Route each photon of the photonic subcircuit compiler on its own path
  ([#1284]) ([**@tobi-forster**], [**@burgholzer**])
- 🔧 Change the defaults of the photonic subcircuit compiler ([#1284])
  ([**@tobi-forster**], [**@burgholzer**])
- ⬆️ Update [munich-quantum-toolkit/workflows] to `v3.0.0` ([#1244])
  ([**@denialhaag**])
- ⚡️ Reuse exact-mapper transitions across layers and avoid rebuilding the
  heuristic search queue when a better placement is found ([#1235])
  ([**@burgholzer**])
- ⬆️ Require Python 3.11.5 or newer ([#1226]) ([**@denialhaag**])
- ⬆️ Update `mqt-core` to version 3.12.0 ([#1217]) ([**@denialhaag**])
- ⬆️ Update QDMI to version 1.4.0 ([#1217]) ([**@denialhaag**])

### Fixed

- 🐛 Include buffered gates when scheduling a `HybridSynthesisMapper` through a
  `NeutralAtomMapper` reference ([#1294]) ([**@denialhaag**])
- 🐛 Make larger shuttling speed factors shorten hybrid schedules and animations
  ([#1294]) ([**@denialhaag**])
- 🐛 Prevent global CZ pulses from coupling unintended pairs in both zoned
  compilers ([#1305]) ([**@denialhaag**], [**@burgholzer**])
- 🐛 Fill storage arrays in order during automatic placement in both zoned
  compilers ([#1269], [#1283]) ([**@denialhaag**], [**@burgholzer**])
- 🐛 Correct the direction of $V$ and $V^\dagger$ rotations in both zoned
  compilers ([#1272]) ([**@burgholzer**])
- 🐛 Export the global Y rotation zone and match CZ zone names to the compiled
  program so MQT NAViz can resolve both targets ([#1258], [#1283])
  ([**@denialhaag**], [**@burgholzer**])
- 🐛 Restore the initial atom placement for each hybrid mapping run. Preserve
  abstract routing operations during native conversion. Use the current atom
  placement for synthesis adjacency and score buffered operations in circuit
  order, including the effect of earlier gates on bridge selection. A full remap
  commits each operation once ([#1243]) ([**@burgholzer**])
- 🐛 Start exact Clifford gate-count and depth searches with small SAT instances
  and stop synthesis if Z3 returns `unknown` ([#1242]) ([**@burgholzer**])
- 🐛 Make greedy placement and layer splitting in the superconducting heuristic
  mapper independent of the iteration order of the two-qubit gate counts
  ([#1241]) ([**@burgholzer**])
- 🐛 Preserve global Hadamards and other supported single-qubit gates in both
  zoned compilers ([#1240]) ([**@burgholzer**])
- 🐛 Let the routing-aware compiler find the nearest free storage column in
  constant time, including on arrays that share column coordinates ([#1238])
  ([**@burgholzer**])
- 🐛 Clarify when the zoned neutral-atom A* placer reaches its queue limit
  ([#1237]) ([**@burgholzer**])
- 🐛 Preserve controlled and native two-qubit gates in both superconducting
  mappers. Use either operand order for symmetric gates and use gate-specific
  error rates in fidelity-aware routing ([#1235]) ([**@burgholzer**])
- 🐛 Preserve idle input qubits in the initial layout and output permutation of
  both superconducting mappers when the circuit fits the device ([#1234])
  ([**@burgholzer**])

### Removed

- 🔥 Remove the photonic paper evaluation from `eval/ph` and the `evaluation`
  dependency group ([#1279]) ([**@tobi-forster**])
- 🔥 Remove the attribute for querying the version of the Python package
  ([#1259]) ([**@denialhaag**])

## [3.11.0] - 2026-10-12

_If you are upgrading: please see [`UPGRADING.md`](UPGRADING.md#3110)._

### Changed

- ⬆️ Update `mqt-core` to version 3.11.0 ([#1188]) ([**@denialhaag**])
- ⬆️ Update `clang-tidy` to version 23 ([#1176]) ([**@denialhaag**])

## [3.10.0] - 2026-09-12

_If you are upgrading: please see [`UPGRADING.md`](UPGRADING.md#3100)._

### Added

- 🎉 Add a photonic subcircuit compiler with loss-aware routing and batched
  phase optimization ([#1059]) ([**@tobi-forster**], [**@burgholzer**])
- ✨ Provide extended neutral-atom OpenQASM serialization through
  `na::serializeOpenQASM` ([#1124]) ([**@burgholzer**])
- ✨ Provide the neutral-atom QDMI device and client integration transferred
  from MQT Core, preserving distinct registered devices with the same name
  ([#1111]) ([**@denialhaag**], [**@burgholzer**])

### Changed

- 🔧 Use Ninja and shared CMake presets on all platforms, removing `-windows`
  from preset names ([#1158]) ([**@denialhaag**])
- 💥 Require CMake 3.28 or newer for source builds and embedded projects
  ([#1146]) ([**@burgholzer**])
- ⬆️ Update `mqt-core` to version 3.10.0 ([#1144]) ([**@denialhaag**],
  [**@burgholzer**])
- ⬆️ Update `nanobind` to version 3.0.1 ([#1144]) ([**@denialhaag**],
  [**@burgholzer**])
- 💥 Require Python 3.11 or newer ([#1126]) ([**@denialhaag**])
- 📦 Publish one split-mode `cp311-abi3` wheel for GIL-enabled CPython 3.11 and
  newer ([#1144]) ([**@denialhaag**])
- 📦 Publish one `cp315-abi3t` wheel for free-threaded CPython 3.15 and newer
  ([#1144]) ([**@denialhaag**])
- 💥 Raise the minimum Qiskit version from 1.0.0 to 2.1.0 ([#1144])
  ([**@denialhaag**])
- ♻️ Own the `singleQubitGateFusion`, `decomposeSWAP`, `cancelCNOTs`, and
  `replaceMCXWithMCZ` circuit transformations ([#1125]) ([**@simon1hofmann**],
  [**@burgholzer**])
- ♻️ Own the neutral-atom computation IR and circuit operations ([#1111])
  ([**@denialhaag**], [**@burgholzer**])
- 💥 Drop support for x86 macOS and stop publishing the respective wheels
  ([#1126]) ([**@denialhaag**])
- ⬆️ Raise the macOS deployment target to 13.3 to enable `std::format` in libc++
  ([#1126]) ([**@denialhaag**])

### Fixed

- 🐛 Preserve mid-circuit measurements, resets, and barriers during single-qubit
  gate fusion ([#1125]) ([**@burgholzer**])
- 🐛 Preserve bijective layouts when the heuristic mapper moves logical qubits
  ([#1153]) ([**@burgholzer**])
- 🐛 Preserve the input circuit name during mapping ([#1154])
  ([**@burgholzer**])
- 🐛 Handle Qiskit targets without calibration properties ([#1152])
  ([**@burgholzer**])

## [3.9.0] - 2026-08-24

_If you are upgrading: please see [`UPGRADING.md`](UPGRADING.md#390)._

### Added

- 🐍 Start building CPython 3.15 wheels ([#1096]) ([**@denialhaag**])

### Changed

- ⬆️ Update `mqt-core` to version 3.9.0 ([#1116]) ([**@denialhaag**])
- ⬆️ Update `nanobind` to version 2.15.0 ([#1116]) ([**@denialhaag**])
- ♻️ Move output-permutation measurement construction from MQT Core into QMAP
  ([#1106]) ([**@simon1hofmann**])

## [3.8.0] - 2026-07-09

_If you are upgrading: please see [`UPGRADING.md`](UPGRADING.md#380)._

### Changed

- ⬆️ Update `mqt-core` to version 3.7.0 ([#1069]) ([**@denialhaag**])
- ⬆️ Update `nanobind` to version 2.13.0 ([#1069]) ([**@denialhaag**])
- ♻️ Move auxiliary datastructures used in, e.g., NASP and NALAC from MQT Core
  to QMAP ([#1058]) ([**@ystade**])

### Removed

- 📝 Remove support for generating LaTeX documentation ([#1057])
  ([**@denialhaag**])

## [3.7.0] - 2026-06-17

_If you are upgrading: please see [`UPGRADING.md`](UPGRADING.md#370)._

### Added

- 🚸 Add [CMake presets] to provide a standardized and reproducible way to
  configure builds ([#1020]) ([**@denialhaag**])

### Changed

- ⬆️ Update [munich-quantum-toolkit/workflows] to `v2.0.1` ([#1020])
  ([**@denialhaag**])
- 🎨 Add two-qubit gate layer to decomposer interface in zoned neutral atom
  compiler ([#976]) ([**@ystade**])
- ⬆️ Update `mqt-core` to version 3.6.0 ([#1011]) ([**@denialhaag**])
- ⬆️ Update `nanobind` to version 2.12.0 ([#1011]) ([**@denialhaag**])

### Fixed

- 🐛 Fix condition to detect previously unrecognized reuse opportunities
  ([#953]) ([**@ystade**])

## [3.6.0] - 2026-02-24

_If you are upgrading: please see [`UPGRADING.md`](UPGRADING.md#360)._

### Added

- ✨ Add a (no-op) decomposer component to the zoned neutral atom compiler
  ([#902]) ([**@ystade**])

### Changed

- ⬆️ Update `spdlog` to version 1.17.0 ([#921]) ([**@denialhaag**])
- ⬆️ Update `mqt-core` to version 3.4.1 ([#924]) ([**@denialhaag**])
- ⬆️ Update `nanobind` to version 2.11.0 ([#924]) ([**@denialhaag**])
- 🔧 Replace `mypy` with `ty` ([#912]) ([**@denialhaag**])
- ♻️ Migrate Python bindings from `pybind11` to `nanobind` ([#911], [#916])
  ([**@denialhaag**])
- 📦️ Provide Stable ABI wheels for Python 3.12+ ([#911]) ([**@denialhaag**])

## [3.5.0] - 2025-12-16

_If you are upgrading: please see [`UPGRADING.md`](UPGRADING.md#350)._

### Added

- ✨ Add iterative diving search as a more efficient placement heuristic method
  ([#862]) ([**@ystade**])
- ✨ Add relaxed routing method to the zoned neutral atom compiler ([#859])
  ([**@ystade**])

### Changed

- 👷 Stop testing on `ubuntu-22.04` and `ubuntu-22.04-arm` runners ([#874])
  ([**@denialhaag**])
- 👷 Stop testing with `clang-19` and start testing with `clang-21` ([#874])
  ([**@denialhaag**])
- 👷 Fix macOS tests with Homebrew Clang via new
  [munich-quantum-toolkit/workflows] version ([#874]) ([**@denialhaag**])
- 👷 Re-enable macOS tests with GCC by disabling module scanning ([#874])
  ([**@denialhaag**])
- ✨ Enable code generation for relaxed routing constraints ([#848])
  ([**@ystade**])
- ✨ Add `max_filling_factor` to scheduler in Zoned Neutral Atom Compiler
  ([#847]) ([**@ystade**])
- ✨ Added extension to the hybrid routing mapper to also support Bridge gates,
  Passby moves and Flying ancillas ([#832]) ([**@lsschmid**])
- ✨ Added hybrid synthesis routing for iterative circuit constructions ([#832])
  ([**@lsschmid**])

### Removed

- 🔥 Remove wheel builds for Python 3.13t ([#874]) ([**@denialhaag**])

## [3.4.0] - 2025-10-15

_If you are upgrading: please see [`UPGRADING.md`](UPGRADING.md#340)._

### Added

- 👷 Enable testing on Python 3.14 ([#796]) ([**@denialhaag**])

### Changed

- 📝 Improve error message in the NA compiler ([#804]) ([**@ystade**])
- ⬆️ Bump minimum required `mqt-core` version to `3.3.1` ([#803])
  ([**@denialhaag**], [**@ystade**])

### Fixed

- 🐛 Fix logging level parameter values and error/warning messages ([#793])
  ([**@ystade**])

### Removed

- 🔥 Drop support for Python 3.9 ([#767]) ([**@denialhaag**])

## [3.3.1] - 2025-08-07

### Fixed

- 🐛 Fix lookup of discrete columns in routing-aware compiler ([#728])
  ([**@ystade**])

## [3.3.0] - 2025-08-04

_If you are upgrading: please see [`UPGRADING.md`](UPGRADING.md#330)._

### Added

- 🐍 Start building CPython 3.14 wheels ([#717]) ([**@denialhaag**])

### Changed

- ⬆️ Bump minimum required `mqt-core` version to `3.2.1` ([#720])
  ([**@denialhaag**])
- ⬆️ Require C++20 ([#720]) ([**@denialhaag**])
- ♻️ Neutral Atom Compiler: Merge Placement and Routing stage into a Layout
  Synthesis stage ([#713]) ([**@ystade**])
- ✨ Expose enums to Python via `pybind11`'s new (`enum.Enum`-compatible)
  `py::native_enum` ([#715]) ([**@denialhaag**])

### Fixed

- 🚸 Make function to export architecture in `.namachine` format available from
  Python ([#719]) ([**@ystade**])
- 🚸 Increase binary compatibility between `mqt-qmap`, `mqt-core`, and
  `mqt-qcec` ([#714]) ([**@denialhaag**])

## [3.2.0] - 2025-07-16

_If you are upgrading: please see [`UPGRADING.md`](UPGRADING.md#320)._

### Changed

- ♻️ Restructure the Python code to introduce modules ([#665])
  ([**@denialhaag**])
- ♻️ Restructure the C++ code for the Python bindings to mirror the introduced
  Python modules ([#665]) ([**@denialhaag**])
- ⬆️ Bump minimum required `mqt-core` version to `3.1.0` ([#694])
  ([**@denialhaag**])
- ⬆️ Bump minimum required `pybind11` version to `3.0.0` ([#694])
  ([**@denialhaag**])

### Fixed

- 🐛 Fix out-of-bounds access to the vector of reuse qubits ([#712])
  ([**@ystade**])

### Removed

- 🔥 Remove CMake function `add_mqt_qmap_binding` ([#665]) ([**@denialhaag**])

## [3.1.3] - 2025-05-28

### Fixed

- 🐛 Fix the CD pipeline by changing the statistics struct in the zoned neutral
  atom compiler ([#661]) ([**@ystade**])

## [3.1.2] - 2025-05-27

### Fixed

- 🐛 Entirely deactivate PDF export in documentation build ([#660])
  ([**@ystade**])
- 📝 Append the docstring for the `__init__` method to the class docstring in
  the documentation ([#660]) ([**@ystade**])

## [3.1.1] - 2025-05-27

### Fixed

- 🐛 Deactivate PDF export in the documentation build ([#659]) ([**@ystade**])

## [3.1.0] - 2025-05-26

### Added

- ✨ Add new compilers for zoned neutral atom architectures (a routing-agnostic
  and routing-aware compiler) ([#624]) ([**@ystade**])
- ✨ Add a new CMake function `add_mqt_qmap_binding` to add a Python binding
  library ([#624]) ([**@ystade**])

### Changed

- ♻️ Move the C++ code for the Python bindings to the top-level `bindings`
  directory ([#624]) ([**@ystade**])
- ♻️ Move all Python code (no tests) to the top-level `python` directory
  ([#624]) ([**@ystade**])
- ♻️ Restructure the Python bindings for neutral atom tools into separate
  modules ([#624]) ([**@ystade**])

## [3.0.0] - 2025-05-08

_If you are upgrading: please see [`UPGRADING.md`](UPGRADING.md#300)._

### Added

- ✨ Support Qiskit 2.0+ ([#610]) ([**@burgholzer**])

### Changed

- 🚚 Move MQT QMAP to the [munich-quantum-toolkit] GitHub organization
- ♻️ Use the `mqt-core` Python package for handling circuits ([#418])
  ([**@burgholzer**])
- ⬆️ Bump minimum required CMake version to `3.24.0` ([#621])
  ([**@burgholzer**])
- ♻️ Adopt new `NAComputation` in NASP tool ([#608]) ([**@ystade**])
- ♻️ Isolate NALAC from the main library ([#608], [#609]) ([**@ystade**])
- 📝 Rework existing project documentation ([#614]) ([**@burgholzer**])

### Removed

- 🔥 Remove teleportation support for the heuristic mapping ([#621])
  ([**@burgholzer**])
- 🔥 Remove support for `BackendV1` Qiskit backends ([#610]) ([**@burgholzer**])
- 🔥 Remove support for `.real`, `.qc`, `.tfc`, and `GRCS` files ([#621])
  ([**@burgholzer**])
- 🔥 Remove `yaml-cpp` dependency ([#608]) ([**@ystade**])

## [2.8.0] - 2024-11-18

_📚 Refer to the [GitHub Release Notes] for previous changelogs._

<!-- Version links -->

[unreleased]: https://github.com/munich-quantum-toolkit/qmap/compare/v3.11.0...HEAD
[3.11.0]: https://github.com/munich-quantum-toolkit/qmap/releases/tag/v3.11.0
[3.10.0]: https://github.com/munich-quantum-toolkit/qmap/releases/tag/v3.10.0
[3.9.0]: https://github.com/munich-quantum-toolkit/qmap/releases/tag/v3.9.0
[3.8.0]: https://github.com/munich-quantum-toolkit/qmap/releases/tag/v3.8.0
[3.7.0]: https://github.com/munich-quantum-toolkit/qmap/releases/tag/v3.7.0
[3.6.0]: https://github.com/munich-quantum-toolkit/qmap/releases/tag/v3.6.0
[3.5.0]: https://github.com/munich-quantum-toolkit/qmap/releases/tag/v3.5.0
[3.4.0]: https://github.com/munich-quantum-toolkit/qmap/releases/tag/v3.4.0
[3.3.1]: https://github.com/munich-quantum-toolkit/qmap/releases/tag/v3.3.1
[3.3.0]: https://github.com/munich-quantum-toolkit/qmap/releases/tag/v3.3.0
[3.2.0]: https://github.com/munich-quantum-toolkit/qmap/releases/tag/v3.2.0
[3.1.3]: https://github.com/munich-quantum-toolkit/qmap/releases/tag/v3.1.3
[3.1.2]: https://github.com/munich-quantum-toolkit/qmap/releases/tag/v3.1.2
[3.1.1]: https://github.com/munich-quantum-toolkit/qmap/releases/tag/v3.1.1
[3.1.0]: https://github.com/munich-quantum-toolkit/qmap/releases/tag/v3.1.0
[3.0.0]: https://github.com/munich-quantum-toolkit/qmap/releases/tag/v3.0.0
[2.8.0]: https://github.com/munich-quantum-toolkit/qmap/releases/tag/v2.8.0

<!-- PR links (sorted by PR number in descending order) -->

[#1305]: https://github.com/munich-quantum-toolkit/qmap/pull/1305
[#1304]: https://github.com/munich-quantum-toolkit/qmap/pull/1304
[#1303]: https://github.com/munich-quantum-toolkit/qmap/pull/1303
[#1302]: https://github.com/munich-quantum-toolkit/qmap/pull/1302
[#1294]: https://github.com/munich-quantum-toolkit/qmap/pull/1294
[#1286]: https://github.com/munich-quantum-toolkit/qmap/pull/1286
[#1284]: https://github.com/munich-quantum-toolkit/qmap/pull/1284
[#1283]: https://github.com/munich-quantum-toolkit/qmap/pull/1283
[#1282]: https://github.com/munich-quantum-toolkit/qmap/pull/1282
[#1279]: https://github.com/munich-quantum-toolkit/qmap/pull/1279
[#1272]: https://github.com/munich-quantum-toolkit/qmap/pull/1272
[#1271]: https://github.com/munich-quantum-toolkit/qmap/pull/1271
[#1269]: https://github.com/munich-quantum-toolkit/qmap/pull/1269
[#1259]: https://github.com/munich-quantum-toolkit/qmap/pull/1259
[#1258]: https://github.com/munich-quantum-toolkit/qmap/pull/1258
[#1244]: https://github.com/munich-quantum-toolkit/qmap/pull/1244
[#1243]: https://github.com/munich-quantum-toolkit/qmap/pull/1243
[#1242]: https://github.com/munich-quantum-toolkit/qmap/pull/1242
[#1241]: https://github.com/munich-quantum-toolkit/qmap/pull/1241
[#1240]: https://github.com/munich-quantum-toolkit/qmap/pull/1240
[#1238]: https://github.com/munich-quantum-toolkit/qmap/pull/1238
[#1237]: https://github.com/munich-quantum-toolkit/qmap/pull/1237
[#1236]: https://github.com/munich-quantum-toolkit/qmap/pull/1236
[#1235]: https://github.com/munich-quantum-toolkit/qmap/pull/1235
[#1234]: https://github.com/munich-quantum-toolkit/qmap/pull/1234
[#1226]: https://github.com/munich-quantum-toolkit/qmap/pull/1226
[#1217]: https://github.com/munich-quantum-toolkit/qmap/pull/1217
[#1188]: https://github.com/munich-quantum-toolkit/qmap/pull/1188
[#1176]: https://github.com/munich-quantum-toolkit/qmap/pull/1176
[#1158]: https://github.com/munich-quantum-toolkit/qmap/pull/1158
[#1154]: https://github.com/munich-quantum-toolkit/qmap/pull/1154
[#1153]: https://github.com/munich-quantum-toolkit/qmap/pull/1153
[#1152]: https://github.com/munich-quantum-toolkit/qmap/pull/1152
[#1146]: https://github.com/munich-quantum-toolkit/qmap/pull/1146
[#1144]: https://github.com/munich-quantum-toolkit/qmap/pull/1144
[#1126]: https://github.com/munich-quantum-toolkit/qmap/pull/1126
[#1125]: https://github.com/munich-quantum-toolkit/qmap/pull/1125
[#1124]: https://github.com/munich-quantum-toolkit/qmap/pull/1124
[#1116]: https://github.com/munich-quantum-toolkit/qmap/pull/1116
[#1111]: https://github.com/munich-quantum-toolkit/qmap/pull/1111
[#1106]: https://github.com/munich-quantum-toolkit/qmap/pull/1106
[#1096]: https://github.com/munich-quantum-toolkit/qmap/pull/1096
[#1069]: https://github.com/munich-quantum-toolkit/qmap/pull/1069
[#1059]: https://github.com/munich-quantum-toolkit/qmap/pull/1059
[#1058]: https://github.com/munich-quantum-toolkit/qmap/pull/1058
[#1057]: https://github.com/munich-quantum-toolkit/qmap/pull/1057
[#1020]: https://github.com/munich-quantum-toolkit/qmap/pull/1020
[#1011]: https://github.com/munich-quantum-toolkit/qmap/pull/1011
[#976]: https://github.com/munich-quantum-toolkit/qmap/pull/976
[#953]: https://github.com/munich-quantum-toolkit/qmap/pull/953
[#924]: https://github.com/munich-quantum-toolkit/qmap/pull/924
[#921]: https://github.com/munich-quantum-toolkit/qmap/pull/921
[#916]: https://github.com/munich-quantum-toolkit/qmap/pull/916
[#912]: https://github.com/munich-quantum-toolkit/qmap/pull/912
[#911]: https://github.com/munich-quantum-toolkit/qmap/pull/911
[#902]: https://github.com/munich-quantum-toolkit/qmap/pull/902
[#874]: https://github.com/munich-quantum-toolkit/qmap/pull/874
[#862]: https://github.com/munich-quantum-toolkit/qmap/pull/862
[#859]: https://github.com/munich-quantum-toolkit/qmap/pull/859
[#848]: https://github.com/munich-quantum-toolkit/qmap/pull/848
[#847]: https://github.com/munich-quantum-toolkit/qmap/pull/847
[#832]: https://github.com/munich-quantum-toolkit/qmap/pull/832
[#804]: https://github.com/munich-quantum-toolkit/qmap/pull/804
[#803]: https://github.com/munich-quantum-toolkit/qmap/pull/803
[#796]: https://github.com/munich-quantum-toolkit/qmap/pull/796
[#793]: https://github.com/munich-quantum-toolkit/qmap/pull/793
[#767]: https://github.com/munich-quantum-toolkit/qmap/pull/767
[#728]: https://github.com/munich-quantum-toolkit/qmap/pull/728
[#720]: https://github.com/munich-quantum-toolkit/qmap/pull/720
[#719]: https://github.com/munich-quantum-toolkit/qmap/pull/719
[#717]: https://github.com/munich-quantum-toolkit/qmap/pull/717
[#715]: https://github.com/munich-quantum-toolkit/qmap/pull/715
[#714]: https://github.com/munich-quantum-toolkit/qmap/pull/714
[#713]: https://github.com/munich-quantum-toolkit/qmap/pull/713
[#712]: https://github.com/munich-quantum-toolkit/qmap/pull/712
[#694]: https://github.com/munich-quantum-toolkit/qmap/pull/694
[#665]: https://github.com/munich-quantum-toolkit/qmap/pull/665
[#661]: https://github.com/munich-quantum-toolkit/qmap/pull/661
[#660]: https://github.com/munich-quantum-toolkit/qmap/pull/660
[#659]: https://github.com/munich-quantum-toolkit/qmap/pull/659
[#624]: https://github.com/munich-quantum-toolkit/qmap/pull/624
[#621]: https://github.com/munich-quantum-toolkit/qmap/pull/621
[#614]: https://github.com/munich-quantum-toolkit/qmap/pull/614
[#610]: https://github.com/munich-quantum-toolkit/qmap/pull/610
[#609]: https://github.com/munich-quantum-toolkit/qmap/pull/609
[#608]: https://github.com/munich-quantum-toolkit/qmap/pull/608
[#418]: https://github.com/munich-quantum-toolkit/qmap/pull/418

<!-- Contributor -->

[**@burgholzer**]: https://github.com/burgholzer
[**@simon1hofmann**]: https://github.com/simon1hofmann
[**@ystade**]: https://github.com/ystade
[**@denialhaag**]: https://github.com/denialhaag
[**@lsschmid**]: https://github.com/lsschmid
[**@tobi-forster**]: https://github.com/tobi-forster

<!-- General links -->

[Keep a Changelog]: https://keepachangelog.com/en/1.1.0/
[Common Changelog]: https://common-changelog.org
[Semantic Versioning]: https://semver.org/spec/v2.0.0.html
[GitHub Release Notes]: https://github.com/munich-quantum-toolkit/qmap/releases
[munich-quantum-toolkit]: https://github.com/munich-quantum-toolkit
[CMake presets]: https://cmake.org/cmake/help/latest/manual/cmake-presets.7.html
[munich-quantum-toolkit/workflows]: https://github.com/munich-quantum-toolkit/workflows
