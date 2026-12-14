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

#include "ir/QuantumComputation.hpp"
#include "ir/operations/OpType.hpp"

#include <nlohmann/json_fwd.hpp>
#include <optional>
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

  /**
   * @brief Check the input circuit before scheduling.
   * @details A broadcast applies the same gate with the same finite parameters
   * to every qubit exactly once in consecutive operations. When a gate supports
   * both modes, group complete broadcasts and keep the remaining gates local.
   * @return A circuit with broadcasts grouped, or std::nullopt if the scheduler
   * can use the input directly.
   * @throws std::invalid_argument If a gate is undeclared or malformed, or a
   * required global layer is incomplete.
   */
  [[nodiscard]] auto validate(const qc::QuantumComputation& circuit) const
      -> std::optional<qc::QuantumComputation>;
};
} // namespace na::zoned
