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

#include "ir/Definitions.hpp"
#include "ir/QuantumComputation.hpp"
#include "ir/operations/CompoundOperation.hpp"
#include "ir/operations/Control.hpp"
#include "ir/operations/OpType.hpp"
#include "ir/operations/Operation.hpp"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <nlohmann/json.hpp>
#include <numeric>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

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

namespace {
using Operations = std::span<const std::unique_ptr<qc::Operation>>;

auto markTarget(const qc::Qubit target, std::vector<bool>& seen) -> bool {
  if (target >= seen.size() || seen[target]) {
    return false;
  }
  seen[target] = true;
  return true;
}

auto makeUnsupportedGateError(const qc::Operation& op)
    -> std::invalid_argument {
  const auto& controls = op.getControls();
  const bool negative = std::ranges::any_of(controls, [](const auto& control) {
    return control.type == qc::Control::Type::Neg;
  });
  return std::invalid_argument(
      "Unsupported native gate: " + std::string(controls.size(), 'c') +
      qc::toString(op.getType()) + (negative ? " with negative control" : ""));
}

/// Check that a global layer applies the same gate to every qubit once.
auto checkGlobalLayer(Operations layer, const std::set<qc::OpType>& global,
                      const std::size_t nQubits, std::vector<bool>& seen)
    -> void {
  if (layer.empty()) {
    throw std::invalid_argument("Empty native global gate");
  }
  const auto& first = *layer.front();
  if (first.isControlled()) {
    throw makeUnsupportedGateError(first);
  }
  const auto type = first.getType();
  if (!global.contains(type) || !qc::isSingleQubitGate(type)) {
    throw std::invalid_argument("Undeclared native global gate: " +
                                first.getName());
  }
  if (layer.size() != nQubits) {
    throw std::invalid_argument("Native global gate " + first.getName() +
                                " must target every qubit exactly once");
  }
  const auto& parameters = first.getParameter();
  seen.assign(nQubits, false);
  for (const auto& gate : layer) {
    if (gate->isControlled()) {
      throw makeUnsupportedGateError(*gate);
    }
    if (!gate->isStandardOperation() || gate->getType() != type ||
        gate->getParameter() != parameters || gate->getNtargets() != 1 ||
        !markTarget(gate->getTargets().front(), seen)) {
      throw std::invalid_argument("Native global gate " + first.getName() +
                                  " must apply the same parameters to every "
                                  "qubit exactly once in a consecutive layer");
    }
  }
}

auto unwrapLocalGate(const qc::Operation& op, const std::set<qc::OpType>& local)
    -> const qc::Operation& {
  const auto* gate = &op;
  while (gate->isCompoundOperation()) {
    const auto& wrapper = dynamic_cast<const qc::CompoundOperation&>(*gate);
    if (wrapper.size() != 1 || wrapper.isControlled()) {
      return op;
    }
    gate = wrapper.front().get();
  }
  if (gate != &op && gate->isStandardOperation() && gate->isSingleQubitGate() &&
      gate->getNtargets() == 1 && local.contains(gate->getType())) {
    return *gate;
  }
  return op;
}
} // namespace

auto NativeGates::validate(const qc::QuantumComputation& circuit) const
    -> std::optional<qc::QuantumComputation> {
  std::optional<qc::QuantumComputation> normalized;
  std::size_t written = 0;
  const auto nQubits = circuit.getNqubits();
  std::vector<bool> seen;
  const auto coversAllQubits = [&](const qc::Targets& targets) {
    if (targets.size() != nQubits) {
      return false;
    }
    seen.assign(nQubits, false);
    for (const auto target : targets) {
      if (!markTarget(target, seen)) {
        return false;
      }
    }
    return true;
  };

  Operations remaining(circuit.begin(), circuit.end());
  while (!remaining.empty()) {
    const auto& op = unwrapLocalGate(*remaining.front(), local);
    const auto type = op.getType();
    const auto* scheduledGate = &op;
    std::size_t count = 1;
    if (!op.isStandardOperation()) {
      const auto* compound = dynamic_cast<const qc::CompoundOperation*>(&op);
      if (compound == nullptr) {
        throw makeUnsupportedGateError(op);
      }
      checkGlobalLayer(compound->getOps(), global, nQubits, seen);
      if (nQubits == 1) {
        scheduledGate = compound->front().get();
      }
    } else if (const auto& controls = op.getControls(); !controls.empty()) {
      if (!cz || type != qc::Z || op.getNtargets() != 1 ||
          controls.size() != 1 ||
          controls.begin()->type != qc::Control::Type::Pos ||
          controls.begin()->qubit >= nQubits ||
          op.getTargets().front() >= nQubits) {
        throw makeUnsupportedGateError(op);
      }
    } else if (type == qc::Barrier) {
      if (!coversAllQubits(op.getTargets())) {
        throw makeUnsupportedGateError(op);
      }
    } else if (!qc::isSingleQubitGate(type)) {
      throw makeUnsupportedGateError(op);
    } else if (op.getNtargets() == 1) {
      if (op.getTargets().front() >= nQubits) {
        throw makeUnsupportedGateError(op);
      }
      if (!local.contains(type)) {
        count = std::min(nQubits, remaining.size());
        checkGlobalLayer(remaining.first(count), global, nQubits, seen);
      }
    } else if (op.getNtargets() == 0 || !global.contains(type) ||
               !coversAllQubits(op.getTargets())) {
      throw makeUnsupportedGateError(op);
    }
    const bool wrapped = scheduledGate != remaining.front().get();
    if (!normalized && (wrapped || count > 1)) {
      normalized.emplace(circuit);
    }
    if (normalized) {
      const auto read = circuit.size() - remaining.size();
      auto& gate = normalized->at(written);
      if (wrapped) {
        gate = scheduledGate->clone();
      } else if (read != written) {
        gate = std::move(normalized->at(read));
      }
      if (count > 1) {
        auto& targets = gate->getTargets();
        targets.resize(count);
        std::iota(targets.begin(), targets.end(), qc::Qubit{0});
      }
    }
    ++written;
    remaining = remaining.subspan(count);
  }
  if (normalized) {
    normalized->resize(written);
  }
  return normalized;
}
} // namespace na::zoned
