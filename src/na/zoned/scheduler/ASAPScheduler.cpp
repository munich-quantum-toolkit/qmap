/*
 * Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
 * Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
 * All rights reserved.
 *
 * SPDX-License-Identifier: MIT
 *
 * Licensed under the MIT License
 */

#include "na/zoned/scheduler/ASAPScheduler.hpp"

#include "ir/Definitions.hpp"
#include "ir/QuantumComputation.hpp"
#include "ir/operations/CompoundOperation.hpp"
#include "ir/operations/OpType.hpp"
#include "ir/operations/Operation.hpp"
#include "na/zoned/Architecture.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <functional>
#include <memory>
#include <ranges>
#include <sstream>
#include <stdexcept>
#include <utility>
#include <vector>

namespace na::zoned {
namespace {
auto isGlobal(const qc::Operation& op, const std::size_t width) -> bool {
  // Grouped broadcasts already list every qubit in order. Recognize them
  // without building a set of used qubits.
  if (op.isStandardOperation() &&
      std::ranges::equal(op.getTargets(),
                         std::views::iota(std::size_t{0}, width))) {
    return true;
  }
  // CompoundOperation::isGlobal reads the first gate.
  if (const auto* group = dynamic_cast<const qc::CompoundOperation*>(&op);
      group != nullptr && group->empty()) {
    return false;
  }
  return op.isGlobal(width);
}
} // namespace

ASAPScheduler::ASAPScheduler(const Architecture& architecture,
                             const Config& config)
    : architecture_(architecture), config_(config) {
  // Validate maxFillingFactor
  if (config_.maxFillingFactor < 0.0 || config_.maxFillingFactor > 1.0) {
    std::ostringstream oss;
    oss << "Invalid maxFillingFactor: " << config_.maxFillingFactor
        << ". Value must be in the range [0.0, 1.0].";
    throw std::invalid_argument(oss.str());
  }
  // calculate the maximum possible number of two-qubit gates per layer
  for (const auto& zone : architecture_.get().entanglementZones) {
    maxTwoQubitGateNumPerLayer_ +=
        std::max(static_cast<size_t>(1U),
                 static_cast<size_t>(config_.maxFillingFactor *
                                     static_cast<double>(zone->front().nRows *
                                                         zone->front().nCols)));
  }
  if (maxTwoQubitGateNumPerLayer_ == 0) {
    throw std::invalid_argument("Architecture must contain at least one site "
                                "in an entanglement zone");
  }
}
auto ASAPScheduler::schedule(const qc::QuantumComputation& qc) const
    -> SchedulerResult {
  if (qc.empty()) {
    // early exit if there are no operations to schedule
    return SchedulerResult{};
  }
  SchedulerResult result;
  auto& [singleQubitGateLayers, twoQubitGateLayers] = result;
  singleQubitGateLayers.emplace_back();
  // the following vector contains a mapping from qubits to the layer where
  // the next two-qubit gate can be scheduled for that qubit, i.e., the layer
  // after the last layer with a two-qubit gate acting on that qubit
  std::vector<size_t> nextLayerForQubit(qc.getNqubits(), 0);
  for (const auto& op : qc) {
    if (op->getType() == qc::Barrier) {
      if (op->getNqubits() < qc.getNqubits()) {
        throw std::invalid_argument("Only global barriers are allowed.");
      }
      // set the next layer for all qubits to the currently last layer
      assert(twoQubitGateLayers.size() + 1 == singleQubitGateLayers.size());
      std::ranges::fill(nextLayerForQubit, twoQubitGateLayers.size());
    } else if (op->isStandardOperation() && op->getNtargets() == 1 &&
               !op->isControlled()) {
      const auto layer = nextLayerForQubit.at(op->getTargets().front());
      singleQubitGateLayers[layer].emplace_back(*op);
    } else if (op->getType() == qc::Z && op->isStandardOperation() &&
               op->getNtargets() == 1 && op->getNcontrols() == 1) {
      const auto qubit1 = op->getTargets().front();
      const auto qubit2 = op->getControls().cbegin()->qubit;
      auto layer =
          std::max(nextLayerForQubit.at(qubit1), nextLayerForQubit.at(qubit2));
      while (layer < twoQubitGateLayers.size() &&
             twoQubitGateLayers[layer].size() >= maxTwoQubitGateNumPerLayer_) {
        ++layer;
      }
      assert(layer <= twoQubitGateLayers.size());
      if (layer == twoQubitGateLayers.size()) {
        // add a new layer
        singleQubitGateLayers.emplace_back();
        twoQubitGateLayers.emplace_back();
      }
      twoQubitGateLayers[layer].emplace_back(
          std::array{std::min(qubit1, qubit2), std::max(qubit1, qubit2)});
      nextLayerForQubit[qubit1] = layer + 1;
      nextLayerForQubit[qubit2] = layer + 1;
    } else if (qc.getNqubits() > 1 && !op->isControlled() &&
               isGlobal(*op, qc.getNqubits())) {
      const auto layer = std::ranges::max(nextLayerForQubit);
      std::ranges::fill(nextLayerForQubit, layer);
      singleQubitGateLayers[layer].emplace_back(*op);
    } else {
      std::stringstream ss;
      ss << "Operation type not supported: " << op->getType() << " with "
         << op->getNcontrols() << " controls and " << op->getNtargets()
         << " targets";
      throw std::invalid_argument(ss.str());
    }
  }
  return result;
}
} // namespace na::zoned
