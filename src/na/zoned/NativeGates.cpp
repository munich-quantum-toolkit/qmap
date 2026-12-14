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
#include <cmath>
#include <cstddef>
#include <nlohmann/json.hpp>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace na::zoned {
namespace {
auto isSupportedSingleQubitGate(const qc::OpType type) -> bool {
  return type != qc::I && qc::isSingleQubitGate(type);
}
} // namespace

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
      if (qc::toString(type) != name || !isSupportedSingleQubitGate(type)) {
        throw std::invalid_argument("Unsupported gate in native_gates." + key +
                                    ": " + name);
      }
      types.emplace(type);
    }
  }
  return gates;
}

namespace {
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

auto parameterCount(const qc::OpType type) -> std::size_t {
  switch (type) {
  case qc::U:
    return 3;
  case qc::U2:
  case qc::R:
    return 2;
  case qc::P:
  case qc::RX:
  case qc::RY:
  case qc::RZ:
    return 1;
  default:
    return 0;
  }
}

auto checkParameters(const qc::Operation& op) -> void {
  const auto& params = op.getParameter();
  if (params.size() != parameterCount(op.getType()) ||
      !std::ranges::all_of(params,
                           [](const auto p) { return std::isfinite(p); })) {
    throw std::invalid_argument("Invalid parameters for native gate " +
                                op.getName());
  }
}

/// Unwrap a single-qubit gate imported from a custom gate definition.
auto unwrap(const qc::Operation& op) -> const qc::Operation& {
  const auto* gate = &op;
  while (gate->isCompoundOperation()) {
    const auto& wrapper = dynamic_cast<const qc::CompoundOperation&>(*gate);
    if (wrapper.isControlled() || wrapper.size() != 1) {
      return op;
    }
    gate = wrapper.front().get();
  }
  if (gate != &op && (!gate->isSingleQubitGate() || gate->getNtargets() != 1)) {
    throw makeUnsupportedGateError(*gate);
  }
  return *gate;
}

auto matches(const qc::Operation& gate, const qc::Operation& first) -> bool {
  return gate.isStandardOperation() && !gate.isControlled() &&
         gate.getNtargets() == 1 && gate.getType() == first.getType() &&
         gate.getParameter() == first.getParameter();
}

/**
 * @brief Preserve the input metadata for custom schedulers.
 * @details Clone only the gates that survive grouping. The MQT Core copy
 * constructor clones every gate.
 */
struct SchedulingCircuit final : qc::QuantumComputation {
  SchedulingCircuit(const qc::QuantumComputation& input,
                    const std::vector<std::size_t>& broadcasts) {
    nqubits = input.getNqubitsWithoutAncillae();
    nancillae = input.getNancillae();
    nclassics = input.getNcbits();
    name = input.getName();
    quantumRegisters = input.getQuantumRegisters();
    classicalRegisters = input.getClassicalRegisters();
    ancillaRegisters = input.getAncillaRegisters();
    ancillary = input.getAncillary();
    garbage = input.getGarbage();
    globalPhase = input.getGlobalPhase();
    occurringVariables = input.getVariables();
    initialLayout = input.initialLayout;
    outputPermutation = input.outputPermutation;

    const auto width = getNqubits();
    reserve(input.size() - broadcasts.size() * (width - 1));
    auto layer = broadcasts.begin();
    for (std::size_t i = 0; i < input.size();) {
      auto gate = unwrap(*input.at(i)).clone();
      if (layer != broadcasts.end() && *layer == i) {
        auto& targets = gate->getTargets();
        targets.resize(width);
        std::iota(targets.begin(), targets.end(), qc::Qubit{0});
        ++layer;
        i += width;
      } else {
        ++i;
      }
      emplace_back(std::move(gate));
    }
  }
};
} // namespace

auto NativeGates::validate(const qc::QuantumComputation& circuit) const
    -> std::optional<qc::QuantumComputation> {
  const auto width = circuit.getNqubits();
  std::vector<std::size_t> broadcasts;
  // One-based positions let explicit and consecutive layers share the same
  // target check without clearing the array between gates.
  std::vector<std::size_t> last(width);
  bool wrapped = false;
  const auto gateAt = [&](const std::size_t i) -> const qc::Operation& {
    const auto& raw = *circuit.at(i);
    if (!raw.isCompoundOperation()) {
      return raw;
    }
    const auto& gate = unwrap(raw);
    wrapped = wrapped || &gate != &raw;
    return gate;
  };

  for (std::size_t i = 0; i < circuit.size();) {
    const auto& op = gateAt(i);
    const auto type = op.getType();
    const auto visit = [&](const qc::Qubit q) {
      if (q >= width) {
        throw makeUnsupportedGateError(op);
      }
      return std::exchange(last[q], i + 1);
    };
    if (op.isCompoundOperation()) {
      const auto& group = dynamic_cast<const qc::CompoundOperation&>(op);
      if (group.isControlled() || group.empty() || group.size() != width) {
        throw makeUnsupportedGateError(op);
      }
      const auto& first = *group.front();
      checkParameters(first);
      if (!isSupportedSingleQubitGate(first.getType()) ||
          !global.contains(first.getType())) {
        throw makeUnsupportedGateError(first);
      }
      for (const auto& gate : group) {
        if (gate->isControlled()) {
          throw makeUnsupportedGateError(*gate);
        }
        if (!matches(*gate, first) || visit(gate->getTargets().front()) > i) {
          throw std::invalid_argument("Invalid native global gate " +
                                      first.getName());
        }
      }
      ++i;
      continue;
    }
    if (!op.isStandardOperation()) {
      throw makeUnsupportedGateError(op);
    }
    checkParameters(op);
    const auto& targets = op.getTargets();
    if (const auto& controls = op.getControls(); !controls.empty()) {
      if (!cz || type != qc::Z || targets.size() != 1 || controls.size() != 1 ||
          controls.begin()->type != qc::Control::Type::Pos ||
          controls.begin()->qubit >= width || targets.front() >= width ||
          controls.begin()->qubit == targets.front()) {
        throw makeUnsupportedGateError(op);
      }
    } else if (type != qc::Barrier &&
               (!isSupportedSingleQubitGate(type) || targets.empty())) {
      throw makeUnsupportedGateError(op);
    } else if (type == qc::Barrier || targets.size() != 1) {
      if (targets.size() != width ||
          (type != qc::Barrier && !global.contains(type))) {
        throw makeUnsupportedGateError(op);
      }
      for (const auto q : targets) {
        if (visit(q) > i) {
          throw makeUnsupportedGateError(op);
        }
      }
    } else if (width > 1 && global.contains(type)) {
      // A repeated target can leave a valid broadcast in the suffix of a run.
      const bool allowLocal = local.contains(type);
      auto start = i;
      while (i < circuit.size()) {
        const auto& gate = gateAt(i);
        if (!matches(gate, op)) {
          break;
        }
        const auto previous = visit(gate.getTargets().front());
        ++i;
        if (!allowLocal && previous > start) {
          throw std::invalid_argument("Repeated target in native global gate " +
                                      op.getName());
        }
        start = std::max(start, previous);
        if (i - start == width) {
          broadcasts.push_back(start);
          start = i;
        }
      }
      if (!allowLocal && start != i) {
        throw std::invalid_argument("Incomplete native global gate " +
                                    op.getName());
      }
      continue;
    } else if (targets.front() >= width ||
               (!local.contains(type) && !global.contains(type))) {
      throw makeUnsupportedGateError(op);
    }
    ++i;
  }

  if (!wrapped && broadcasts.empty()) {
    return std::nullopt;
  }
  return SchedulingCircuit(circuit, broadcasts);
}
} // namespace na::zoned
