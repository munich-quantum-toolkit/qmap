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

#include "na/zoned/Architecture.hpp"
#include "na/zoned/Types.hpp"

#include <unordered_set>
#include <vector>

namespace na::zoned {
/**
 * The Abstract Base Class for the Placer of the MQT's Zoned Neutral Atom
 * Compiler.
 */
class PlacerBase {
public:
  virtual ~PlacerBase() = default;

  /**
   * @brief Place the qubits for each gate layer.
   * @details Qubits can start in storage or entanglement traps.
   * @param initialPlacement Distinct sites from this architecture, in qubit
   * order.
   * @param twoQubitGateLayers Two-qubit gates grouped by layer.
   * @param reuseQubits Qubits eligible for reuse between consecutive layers.
   * @return The initial placement and the placements during and after each
   * layer.
   */
  [[nodiscard]] virtual auto
  place(Placement initialPlacement,
        const std::vector<TwoQubitGateLayer>& twoQubitGateLayers,
        const std::vector<std::unordered_set<qc::Qubit>>& reuseQubits)
      -> std::vector<Placement> = 0;
};
} // namespace na::zoned
