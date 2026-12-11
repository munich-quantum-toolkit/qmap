/*
 * Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
 * Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
 * All rights reserved.
 *
 * SPDX-License-Identifier: MIT
 *
 * Licensed under the MIT License
 */

#include "na/zoned/NativeGates.hpp"

#include "ir/operations/OpType.hpp"

#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>

namespace na::zoned {
auto NativeGates::fromJSON(const nlohmann::json& spec) -> NativeGates {
  if (!spec.is_object()) {
    throw std::invalid_argument("native_gates must be an object");
  }
  NativeGates gates;
  for (const auto& [key, value] : spec.items()) {
    if (key == "cz") {
      if (!value.is_boolean()) {
        throw std::invalid_argument("native_gates.cz must be a boolean");
      }
      gates.cz = value.get<bool>();
      continue;
    }
    if (key != "global" && key != "local") {
      throw std::invalid_argument("Unknown native_gates field: " + key);
    }
    if (!value.is_array()) {
      throw std::invalid_argument("native_gates." + key + " must be an array");
    }
    auto& types = key == "global" ? gates.global : gates.local;
    for (const auto& gate : value) {
      if (!gate.is_string()) {
        throw std::invalid_argument("Expected a gate name in native_gates." +
                                    key);
      }
      const auto& name = gate.get_ref<const std::string&>();
      const auto type = qc::opTypeFromString(name);
      // Controlled names such as cx also map to their underlying gate type.
      if (qc::toString(type) != name || !qc::isSingleQubitGate(type) ||
          type == qc::I) {
        throw std::invalid_argument("Unsupported gate in native_gates." + key +
                                    ": " + name);
      }
      types.emplace(type);
    }
  }
  return gates;
}
} // namespace na::zoned
