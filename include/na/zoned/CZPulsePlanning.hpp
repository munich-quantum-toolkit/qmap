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

namespace na::zoned {
/**
 * @brief Split wide CZ layers into balanced pulses before reuse analysis.
 * @details The compiler distributes the gates evenly across pulses to limit
 * how many idle atoms need storage at once. Empty single-qubit layers between
 * pulses preserve gate order.
 * @param arch The trap arrays and interaction radius.
 * @param initial The initial placement, which may fit more independent pairs
 * than either grid scan finds.
 * @param layers The decomposed layers to split in place.
 */
void splitCZLayers(const Architecture& arch, const Placement& initial,
                   DecompositionResult& layers);

/**
 * @brief Reassign conflicting CZ gates to other trap pairs in the same pulse.
 * @details Keep the placer's choices if they leave room for all gates.
 */
void reassignCZTrapPairs(const Architecture& arch, const Placement& initial,
                         const TwoQubitGateLayer& gates, Placement& sites);
} // namespace na::zoned
