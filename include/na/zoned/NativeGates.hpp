/*
 * Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
 * Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
 * All rights reserved.
 *
 * SPDX-License-Identifier: MIT
 *
 * Licensed under the MIT License
 */

#pragma once

#include "ir/operations/OpType.hpp"

#include <nlohmann/json_fwd.hpp>
#include <set>

namespace na::zoned {
/// Gates that a zoned architecture accepts in an input circuit.
struct NativeGates {
  std::set<qc::OpType> global; ///< Single-qubit gates applied to every qubit.
  std::set<qc::OpType> local;  ///< Individually addressed single-qubit gates.
  bool cz = false;             ///< Whether the architecture supports CZ.

  /**
   * @brief Read the `native_gates` object from an architecture specification.
   * @details Omitted fields allow no gates of that kind.
   * @throws std::invalid_argument If a field or gate name is invalid.
   */
  [[nodiscard]] static auto fromJSON(const nlohmann::json& spec) -> NativeGates;
};
} // namespace na::zoned
