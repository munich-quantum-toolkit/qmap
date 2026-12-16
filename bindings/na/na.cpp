/*
 * Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
 * Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
 * All rights reserved.
 *
 * SPDX-License-Identifier: MIT
 *
 * Licensed under the MIT License
 */

#include <nanobind/nanobind.h>

namespace nb = nanobind;

// forward declarations
void registerQdmi(nb::module_& m);
void registerStatePreparation(nb::module_& m);
void registerZoned(const nb::module_& m);

NB_MODULE(MQT_QMAP_MODULE_NAME, m) {
  m.doc() = "Neutral-atom mapping and state preparation.";
  auto qdmi = m.def_submodule("qdmi");
  registerQdmi(qdmi);

  auto statePreparation = m.def_submodule("state_preparation");
  registerStatePreparation(statePreparation);

  const auto zoned = m.def_submodule(
      "zoned", "Zoned neutral-atom architectures and compilers.");
  registerZoned(zoned);
}
