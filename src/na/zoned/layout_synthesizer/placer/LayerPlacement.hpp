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

#include "ir/Definitions.hpp"
#include "na/zoned/Architecture.hpp"
#include "na/zoned/Types.hpp"

#include <unordered_set>

namespace na::zoned {
/**
 * @brief Partial placement of a CZ layer for either zoned placer.
 * @details If an operand occupies an entanglement trap, reserve both traps of
 * its pair for that gate when the pair is available. Assign idle atoms to
 * storage and leave gates without a reserved pair for the placer to assign.
 */
struct GatePlacement {
  Placement sites;
  SiteSet reserved;
  TwoQubitGateLayer unplaced;

  GatePlacement(const Architecture& arch, const Placement& previous,
                const TwoQubitGateLayer& gates);
};

/**
 * @brief Reassign CZ gates to other trap pairs within the same layer.
 * @details If the placer cannot fit all gates in one pulse, leave the
 * placement unchanged so the compiler can split the layer.
 */
void reassignCZTrapPairs(const Architecture& arch,
                         const TwoQubitGateLayer& gates, Placement& placement);

/**
 * @brief Select atoms to stay in entanglement traps when storage is too small.
 * @details Prefer atoms eligible for reuse, then operands of the next CZ layer.
 */
auto selectAtomsToKeepInEntanglementZone(
    const Architecture& arch, const Placement& sites,
    const std::unordered_set<qc::Qubit>& reuse, const TwoQubitGateLayer& next)
    -> std::unordered_set<qc::Qubit>;
} // namespace na::zoned
