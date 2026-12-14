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
/// Reserve occupied pairs and park idle atoms before placing the other gates.
struct GatePlacement {
  Placement sites;
  SiteSet reserved;
  TwoQubitGateLayer unplaced;

  GatePlacement(const Architecture& arch, const Placement& previous,
                const TwoQubitGateLayer& gates);
};

/// Keep enough atoms in entanglement traps for the others to fit in storage.
auto atomsWithoutStorage(const Architecture& arch, const Placement& sites,
                         const std::unordered_set<qc::Qubit>& reuse,
                         const TwoQubitGateLayer& next)
    -> std::unordered_set<qc::Qubit>;
} // namespace na::zoned
