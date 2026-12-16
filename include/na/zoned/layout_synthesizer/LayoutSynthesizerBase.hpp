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
 * The Abstract Base Class for the Layout Synthesizer of the MQT's Zoned Neutral
 * Atom Compiler.
 */
class LayoutSynthesizerBase {
public:
  virtual ~LayoutSynthesizerBase() = default;
  /**
   * Collection of the placement and routing results.
   */
  struct Layout {
    std::vector<Placement> placement; ///< The placement of the qubits
    std::vector<Routing> routing;     ///< The routing of the qubits
  };
  /**
   * @brief Place and route the qubits from their starting sites.
   * @details Qubits can start in storage or entanglement traps.
   * @param initialPlacement Distinct sites from this architecture, in qubit
   * order.
   * @param twoQubitGateLayers Two-qubit gates grouped by layer.
   * @param reuseQubits Qubits eligible for reuse between consecutive layers.
   * @return The placements and the routes between them.
   */
  [[nodiscard]] virtual auto
  synthesize(Placement initialPlacement,
             const std::vector<TwoQubitGateLayer>& twoQubitGateLayers,
             const std::vector<std::unordered_set<qc::Qubit>>& reuseQubits)
      -> Layout = 0;
};
} // namespace na::zoned
