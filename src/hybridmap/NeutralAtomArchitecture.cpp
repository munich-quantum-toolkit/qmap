/*
 * Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
 * Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
 * All rights reserved.
 *
 * SPDX-License-Identifier: MIT
 *
 * Licensed under the MIT License
 */

#include "hybridmap/NeutralAtomArchitecture.hpp"

#include "datastructures/SymmetricMatrix.hpp"
#include "hybridmap/NeutralAtomDefinitions.hpp"
#include "hybridmap/NeutralAtomUtils.hpp"
#include "ir/Definitions.hpp"
#include "ir/operations/OpType.hpp"
#include "ir/operations/Operation.hpp"
#include "na/Playback.hpp"
#include "na/ir/entities/Location.hpp"
#include "na/ir/operations/AodOperation.hpp"
#include "na/ir/operations/NAOpType.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <map>
#include <nlohmann/json.hpp>
#include <nlohmann/json_fwd.hpp>
#include <numbers> // added
#include <ranges>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace na {

void NeutralAtomArchitecture::loadJson(const std::string& filename) {
  nlohmann::basic_json<> jsonData;
  std::ifstream architectureFile(filename);

  if (!architectureFile.is_open()) {
    throw std::runtime_error("Could not open file " + filename);
  }
  try {
    architectureFile >> jsonData;
    architectureFile.close();

    // Load properties
    nlohmann::basic_json<> jsonDataProperties = jsonData["properties"];
    properties = Properties(
        jsonDataProperties["nRows"], jsonDataProperties["nColumns"],
        jsonDataProperties["nAods"], jsonDataProperties["nAodCoordinates"],
        jsonDataProperties["interQubitDistance"],
        jsonDataProperties["interactionRadius"],
        jsonDataProperties["blockingFactor"],
        jsonDataProperties["minimalAodDistance"]);

    // Load parameters
    const nlohmann::basic_json<> jsonDataParameters = jsonData["parameters"];
    parameters = Parameters();
    parameters.nQubits = jsonDataParameters["nQubits"];

    // check if qubits can fit in the architecture
    if (parameters.nQubits > properties.getNpositions()) {
      throw std::runtime_error("Number of qubits exceeds number of positions");
    }

    std::map<std::string, qc::fp> gateTimes;
    for (const auto& [key, value] : jsonDataParameters["gateTimes"].items()) {
      gateTimes.emplace(key, value);
    }
    // check if cz and h gates are present (require explicit fallback)
    const auto ensureGateWithFallback = [](auto& map, const std::string& gate,
                                           const std::string& fallback) {
      if (map.contains(gate)) {
        return;
      }
      if (!map.contains(fallback)) {
        throw std::runtime_error("Missing gate entry \"" + gate +
                                 "\" and fallback \"" + fallback + "\"");
      }
      map[gate] = map.at(fallback);
    };

    ensureGateWithFallback(gateTimes, "cz", "none");
    ensureGateWithFallback(gateTimes, "h", "none");
    parameters.gateTimes = gateTimes;
    std::map<std::string, qc::fp> gateAverageFidelities;
    for (const auto& [key, value] :
         jsonDataParameters["gateAverageFidelities"].items()) {
      gateAverageFidelities.emplace(key, value);
    }
    ensureGateWithFallback(gateAverageFidelities, "cz", "none");
    ensureGateWithFallback(gateAverageFidelities, "h", "none");
    parameters.gateAverageFidelities = gateAverageFidelities;
    std::map<NAOpType, qc::fp> shuttlingTimes;

    for (const auto& [key, value] :
         jsonDataParameters["shuttlingTimes"].items()) {
      shuttlingTimes.emplace(naOpTypeFromString(key), value);
    }
    // compute values for SWAP gate
    qc::fp const swapGateTime =
        (gateTimes.at("cz") * 3) + (gateTimes.at("h") * 4);
    qc::fp const swapGateFidelity =
        std::pow(gateAverageFidelities.at("cz"), 3) *
        std::pow(gateAverageFidelities.at("h"), 6);
    parameters.gateTimes.emplace("swap", swapGateTime);
    parameters.gateAverageFidelities.emplace("swap", swapGateFidelity);

    // compute values for Bridge gate
    // precompute bridge circuits
    const auto maxIdx = std::min({
        bridgeCircuits.czDepth.size(),
        bridgeCircuits.hDepth.size(),
        bridgeCircuits.czs.size(),
        bridgeCircuits.hs.size(),
    });
    for (size_t i = 3; i < std::min<std::size_t>(10, maxIdx); ++i) {
      qc::fp const bridgeGateTime =
          (static_cast<qc::fp>(bridgeCircuits.czDepth[i]) *
           gateTimes.at("cz")) +
          (static_cast<qc::fp>(bridgeCircuits.hDepth[i]) * gateTimes.at("h"));
      qc::fp const bridgeFidelity =
          std::pow(gateAverageFidelities.at("cz"), bridgeCircuits.czs[i]) *
          std::pow(gateAverageFidelities.at("h"), bridgeCircuits.hs[i]);
      parameters.gateTimes.emplace("bridge" + std::to_string(i),
                                   bridgeGateTime);
      parameters.gateAverageFidelities.emplace("bridge" + std::to_string(i),
                                               bridgeFidelity);
    }

    parameters.shuttlingTimes = shuttlingTimes;
    std::map<NAOpType, qc::fp> shuttlingAverageFidelities;
    for (const auto& [key, value] :
         jsonDataParameters["shuttlingAverageFidelities"].items()) {
      shuttlingAverageFidelities.emplace(naOpTypeFromString(key), value);
    }
    parameters.shuttlingAverageFidelities =
        std::move(shuttlingAverageFidelities);

    parameters.decoherenceTimes = Parameters::DecoherenceTimes{
        .t1 = jsonDataParameters["decoherenceTimes"]["t1"],
        .t2 = jsonDataParameters["decoherenceTimes"]["t2"],
    };

  } catch (std::exception& e) {
    throw std::runtime_error("Could not parse JSON file " + filename + ": " +
                             e.what());
  }

  // apply changes to the object
  sourcePath = std::filesystem::absolute(filename);
  name = jsonData["name"];

  createCoordinates();
  computeSwapDistances(properties.getInteractionRadius());
  computeNearbyCoordinates();
}
void NeutralAtomArchitecture::createCoordinates() {
  coordinates.reserve(properties.getNpositions());
  for (std::uint16_t i = 0; i < properties.getNpositions(); i++) {
    coordinates.emplace_back(Location{
        .x = static_cast<double>(i % properties.getNcolumns()),
        // NOLINTNEXTLINE(bugprone-integer-division)
        .y = static_cast<double>(i / properties.getNcolumns()),
    });
  }
}
NeutralAtomArchitecture::NeutralAtomArchitecture(const std::string& filename) {
  loadJson(filename);
}

void NeutralAtomArchitecture::computeSwapDistances(
    const qc::fp interactionRadius) {
  // compute diagonal distances
  struct DiagonalDistance {
    std::uint32_t x;
    std::uint32_t y;
    qc::fp distance;
  };
  std::vector<DiagonalDistance> diagonalDistances;

  for (uint32_t i = 0; i < getNcolumns() && i < interactionRadius; i++) {
    for (uint32_t j = i; j < getNrows(); j++) {
      const auto dist = getEuclideanDistance(
          Location{.x = 0.0, .y = 0.0},
          Location{.x = static_cast<double>(i), .y = static_cast<double>(j)});
      if (dist <= interactionRadius) {
        if (dist == 0) {
          continue;
        }
        diagonalDistances.emplace_back(
            DiagonalDistance{.x = i, .y = j, .distance = dist});
        if (i != j) {
          diagonalDistances.emplace_back(
              DiagonalDistance{.x = j, .y = i, .distance = dist});
        }
      } else {
        break;
      }
    }
  }
  // sort diagonal distances by distance
  std::ranges::sort(diagonalDistances,
                    [](const DiagonalDistance& a, const DiagonalDistance& b) {
                      return a.distance < b.distance;
                    });

  // compute swap distances
  swapDistances = qc::SymmetricMatrix<SwapDistance>(getNpositions());

  for (uint32_t coordIndex1 = 0; coordIndex1 < getNpositions(); coordIndex1++) {
    for (uint32_t coordIndex2 = 0; coordIndex2 < coordIndex1; coordIndex2++) {
      auto deltaX = getManhattanDistanceX(coordIndex1, coordIndex2);
      auto deltaY = getManhattanDistanceY(coordIndex1, coordIndex2);

      // check if one can go diagonal to reduce the swap distance
      int32_t swapDistance = 0;
      for (const auto& diagonalDistance :
           std::ranges::reverse_view(diagonalDistances)) {
        while (deltaX >= diagonalDistance.x && deltaY >= diagonalDistance.y) {
          swapDistance += 1;
          deltaX -= diagonalDistance.x;
          deltaY -= diagonalDistance.y;
        }
      }
      if (swapDistance == 0) {
        swapDistance = 1;
      }
      // save swap distance in matrix
      swapDistances(coordIndex1, coordIndex2) = swapDistance - 1;
      swapDistances(coordIndex2, coordIndex1) = swapDistance - 1;
    }
  }
}

void NeutralAtomArchitecture::computeNearbyCoordinates() {
  nearbyCoordinates = std::vector(getNpositions(), std::set<CoordIndex>());
  for (CoordIndex coordIndex = 0; coordIndex < getNpositions(); coordIndex++) {
    for (CoordIndex otherCoordIndex = 0; otherCoordIndex < coordIndex;
         otherCoordIndex++) {
      if (getSwapDistance(coordIndex, otherCoordIndex) == 0) {
        nearbyCoordinates.at(coordIndex).emplace(otherCoordIndex);
        nearbyCoordinates.at(otherCoordIndex).emplace(coordIndex);
      }
    }
  }
}

std::vector<CoordIndex>
NeutralAtomArchitecture::getNN(const CoordIndex idx) const {
  std::vector<CoordIndex> nn;
  if (idx % getNcolumns() != 0) {
    nn.emplace_back(idx - 1);
  }
  if (idx % getNcolumns() != getNcolumns() - 1U) {
    nn.emplace_back(idx + 1);
  }
  if (idx >= getNcolumns()) {
    nn.emplace_back(idx - getNcolumns());
  }
  if (std::cmp_less(idx, getNpositions() - getNcolumns())) {
    nn.emplace_back(idx + getNcolumns());
  }
  return nn;
}

void NeutralAtomArchitecture::checkAnimationPath(
    const std::filesystem::path& path) const {
  if (std::filesystem::exists(path) && std::filesystem::exists(sourcePath) &&
      std::filesystem::equivalent(path, sourcePath)) {
    throw std::invalid_argument(
        "Animation output would overwrite the hybrid architecture: " +
        path.string());
  }
}

void NeutralAtomArchitecture::saveAnimationArchitecture(
    const std::string& filename, const qc::fp shuttlingSpeedFactor) const {
  checkAnimationPath(filename);
  const auto json = getAnimationArchitecture(shuttlingSpeedFactor);
  std::ofstream file(filename);
  file << json;
  file.close();
  if (!file) {
    throw std::runtime_error("Cannot write architecture file: " + filename);
  }
}

std::string NeutralAtomArchitecture::getAnimationArchitecture(
    const qc::fp shuttlingSpeedFactor, const qc::fp minInteraction) const {
  if (!std::isfinite(shuttlingSpeedFactor) || shuttlingSpeedFactor <= 0) {
    throw std::runtime_error(
        "Shuttling speed factor must be positive, but is " +
        std::to_string(shuttlingSpeedFactor));
  }
  const auto spacing = getInterQubitDistance();
  const Playback playback{
      // MQT NAViz uses a smooth move whose peak speed is 1.5 times its
      // average speed. The scheduler uses the average speed.
      .maxSpeed =
          1.5 * getShuttlingTime(NAOpType::AodMove) * shuttlingSpeedFactor,
      .load = getShuttlingTime(NAOpType::AodActivate) / shuttlingSpeedFactor,
      .store = getShuttlingTime(NAOpType::AodDeactivate) / shuttlingSpeedFactor,
      .ry = getGateTime("x"),
      .rz = getGateTime("x"),
      .cz = getGateTime("cz"),
      .interaction = std::max(getInteractionRadius() * spacing, minInteraction),
  };
  const nlohmann::json zone = {
      {"id", "hybrid"},
      {"from", {-spacing, -spacing}},
      {"to", {(getNcolumns() + 1) * spacing, (getNrows() + 1) * spacing}},
  };
  nlohmann::json architecture = {
      {"version", 1},
      {"name", "Hybrid_" + name},
      {"zones", {zone}},
      {"traps", nlohmann::json::array()},
  };
  playback.writeTo(architecture);
  for (size_t col = 0; col < getNcolumns(); ++col) {
    for (size_t row = 0; row < getNrows(); ++row) {
      const auto index = col + (row * getNcolumns());
      const auto x = static_cast<qc::fp>(col) * spacing;
      const auto y = static_cast<qc::fp>(row) * spacing;
      architecture["traps"].push_back({
          {"id", "trap" + std::to_string(index)},
          {"position", {x, y}},
      });
    }
  }
  return architecture.dump(2) + "\n";
}

qc::fp NeutralAtomArchitecture::getOpTime(const qc::Operation* op) const {
  if (op == nullptr) {
    throw std::invalid_argument("Operation must not be null.");
  }
  const auto naOpType = getNAOpType(*op);
  if (naOpType == NAOpType::AodActivate ||
      naOpType == NAOpType::AodDeactivate) {
    return getShuttlingTime(*naOpType);
  }
  if (naOpType == NAOpType::AodMove) {
    const auto v = parameters.shuttlingTimes.at(NAOpType::AodMove);
    const auto* const opAodMove = dynamic_cast<const AodOperation*>(op);
    if (opAodMove == nullptr) {
      throw std::logic_error("An AOD move must be backed by AodOperation.");
    }
    const auto distanceX =
        opAodMove->getMaxDistance(AodOperation::Dimension::X);
    const auto distanceY =
        opAodMove->getMaxDistance(AodOperation::Dimension::Y);
    return (distanceX + distanceY) / v;
  }
  std::string opName;
  const auto nQubits = op->getNqubits();
  for (size_t i = 1; i < nQubits; ++i) {
    opName += 'c';
  }
  if (op->getType() == qc::OpType::P || op->getType() == qc::OpType::RZ) {
    // use time of theta = pi and linearly scale
    opName += 'z';
    auto param = std::abs(op->getParameter().back());
    constexpr auto twoPi = 2 * std::numbers::pi_v<qc::fp>;
    param = std::fmod(param, twoPi);
    if (param > std::numbers::pi_v<qc::fp>) {
      param = twoPi - param; // map to [0, pi]
    }
    return getGateTime(opName) * param / std::numbers::pi_v<qc::fp>;
  }
  opName += op->getName();
  return getGateTime(opName);
}

qc::fp NeutralAtomArchitecture::getOpFidelity(const qc::Operation* op) const {
  if (op == nullptr) {
    throw std::invalid_argument("Operation must not be null.");
  }
  const auto naOpType = getNAOpType(*op);
  if (naOpType == NAOpType::AodActivate ||
      naOpType == NAOpType::AodDeactivate || naOpType == NAOpType::AodMove) {
    return getShuttlingAverageFidelity(*naOpType);
  }
  std::string opName;
  const auto nQubits = op->getNqubits();
  for (size_t i = 1; i < nQubits; ++i) {
    opName += 'c';
  }
  opName += op->getName();
  return getGateAverageFidelity(opName);
}

std::set<CoordIndex>
NeutralAtomArchitecture::getBlockedCoordIndices(const qc::Operation* op) const {
  const auto naOpType = getNAOpType(*op);
  if (op->getNqubits() == 1 || naOpType == NAOpType::AodActivate ||
      naOpType == NAOpType::AodDeactivate || naOpType == NAOpType::AodMove) {
    return op->getUsedQubits();
  }
  std::set<CoordIndex> blockedCoordIndices;
  for (auto coord : op->getUsedQubits()) {
    // qubits in ancilla register
    while (coord >= getNpositions()) {
      coord -= getNpositions();
    }
    for (uint32_t i = 0; i < getNpositions(); ++i) {
      if (i == coord) {
        continue;
      }
      // do a preselection
      // now check exact difference
      const auto distance = getEuclideanDistance(coord, i);
      if (distance <= getBlockingFactor() * getInteractionRadius()) {
        blockedCoordIndices.emplace(i);
        blockedCoordIndices.emplace(i + getNpositions());
        blockedCoordIndices.emplace(i + (2 * getNpositions()));
      }
    }
  }
  return blockedCoordIndices;
}
} // namespace na
