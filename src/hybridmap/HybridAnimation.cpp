/*
 * Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
 * Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
 * All rights reserved.
 *
 * SPDX-License-Identifier: MIT
 *
 * Licensed under the MIT License
 */

#include "hybridmap/HybridAnimation.hpp"

#include "hybridmap/HybridNeutralAtomArchitecture.hpp"
#include "hybridmap/NeutralAtomDefinitions.hpp"
#include "ir/Definitions.hpp"
#include "na/Playback.hpp"
#include "na/ir/operations/AodOperation.hpp"
#include "na/ir/operations/NAOpType.hpp"

#include <array>
#include <cassert>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <nlohmann/json_fwd.hpp>
#include <stdexcept>
#include <string>
#include <system_error>

namespace na {
namespace {
/// MQT NAViz reads plain decimals as fractions of two unsigned 64-bit integers.
std::string navizNumber(const qc::fp value) {
  const auto magnitude = std::abs(value);
  if (magnitude == 0) {
    return "0";
  }
  Playback::validateMagnitude(magnitude);
  // Reserve space for "0." and the largest power of ten that fits in uint64_t.
  constexpr auto decimals = std::numeric_limits<std::uint64_t>::digits10;
  std::array<char, decimals + 2> buffer{};
  auto* const end = std::to_address(buffer.end());
  auto result =
      std::to_chars(buffer.data(), end, magnitude, std::chars_format::fixed);
  if (result.ec == std::errc::value_too_large) {
    // Only fractions with more than 19 decimal places need rounding.
    result = std::to_chars(buffer.data(), end, magnitude,
                           std::chars_format::fixed, decimals);
  }
  return (value < 0 ? "-" : "") + std::string(buffer.data(), result.ptr);
}
} // namespace

AnimationAtoms::AnimationAtoms(const std::map<HwQubit, CoordIndex>& initHwPos,
                               const std::map<HwQubit, CoordIndex>& initFaPos,
                               const NeutralAtomArchitecture& architecture,
                               const qc::fp shuttlingSpeedFactor)
    : arch(&architecture),
      playback{
          // MQT NAViz uses a smooth move whose peak speed is 1.5 times its
          // average speed. The scheduler uses the average speed.
          .maxSpeed = 1.5 * architecture.getShuttlingTime(NAOpType::AodMove) *
                      shuttlingSpeedFactor,
          .load = architecture.getShuttlingTime(NAOpType::AodActivate) /
                  shuttlingSpeedFactor,
          .store = architecture.getShuttlingTime(NAOpType::AodDeactivate) /
                   shuttlingSpeedFactor,
          .ry = architecture.getGateTime("x"),
          .rz = architecture.getGateTime("x"),
          .cz = architecture.getGateTime("cz"),
          .interaction = architecture.getInteractionRadius() *
                         architecture.getInterQubitDistance(),
      } {
  const auto nCols = arch->getNcolumns();
  for (const auto& [id, coord] : initHwPos) {
    coordIdxToId[coord] = id;
    const auto column = coord % nCols;
    const auto row = coord / nCols;
    idToCoord[id] = {column * arch->getInterQubitDistance(),
                     row * arch->getInterQubitDistance()};
  }

  auto flyingAncillaIdxPlusOne = 0;
  const auto hwCount = static_cast<HwQubit>(initHwPos.size());
  for (const auto& [id, coord] : initFaPos) {
    flyingAncillaIdxPlusOne++;
    coordIdxToId[(coord + static_cast<CoordIndex>(2 * arch->getNpositions()))] =
        id + hwCount;
    const auto column = coord % nCols;
    const auto row = coord / nCols;
    const auto offset = arch->getOffsetDistance();
    idToCoord[(id + hwCount)] = {(column * arch->getInterQubitDistance()) +
                                     flyingAncillaIdxPlusOne * offset,
                                 (row * arch->getInterQubitDistance()) +
                                     flyingAncillaIdxPlusOne * offset};
  }
}

std::string AnimationAtoms::placeInitAtoms() const {
  std::string initString;
  for (const auto& [id, coords] : idToCoord) {
    initString += "atom (" + navizNumber(coords.first) + ", " +
                  navizNumber(coords.second) + ") atom" + std::to_string(id) +
                  "\n";
  }
  return initString;
}

std::string AnimationAtoms::opToNAViz(const std::unique_ptr<qc::Operation>& op,
                                      qc::fp startTime) {
  const auto prefix = "@" + navizNumber(startTime) + " ";
  std::string opString;

  if (hasNAOpType(*op, NAOpType::AodActivate)) {
    opString += prefix + "load [\n";
    for (const auto& coordIdx : op->getTargets()) {
      const auto id = coordIdxToId.at(coordIdx);
      opString += "\t atom" + std::to_string(id) + "\n";
    }
    opString += "]\n";
  } else if (hasNAOpType(*op, NAOpType::AodDeactivate)) {
    opString += prefix + "store [\n";
    for (const auto& coordIdx : op->getTargets()) {
      const auto id = coordIdxToId.at(coordIdx);
      opString += "\t atom" + std::to_string(id) + "\n";
    }
    opString += "]\n";
  } else if (hasNAOpType(*op, NAOpType::AodMove)) {
    // update atom coordinates
    const auto* aodOp = dynamic_cast<AodOperation*>(op.get());
    assert(aodOp != nullptr && "An AOD move must be backed by AodOperation");
    const auto startsX = aodOp->getStarts(AodOperation::Dimension::X);
    const auto endsX = aodOp->getEnds(AodOperation::Dimension::X);
    const auto startsY = aodOp->getStarts(AodOperation::Dimension::Y);
    const auto endsY = aodOp->getEnds(AodOperation::Dimension::Y);
    assert(startsX.size() == endsX.size());
    assert(startsY.size() == endsY.size());
    const auto& coordIndices = op->getTargets(); // renamed
    // The list of targets for an AodMove operation must contain pairs of
    // (origin, destination) coordinate indices.
    if (coordIndices.size() % 2 != 0) {
      throw std::logic_error(
          "AodMove targets must be pairs of origin and target indices.");
    }

    // Tolerance for floating point comparisons when matching start coordinates.

    // use that coord indices are pairs of origin and target indices
    for (size_t i = 0; i < coordIndices.size(); i++) {
      if (i % 2 == 0) {
        constexpr qc::fp fpTolerance = 0.0001;
        const auto coordIdx = coordIndices[i];
        if (!coordIdxToId.contains(coordIdx)) {
          throw std::logic_error("AodMove origin index " +
                                 std::to_string(coordIdx) +
                                 " not found in coordIdxToId map.");
        }
        const auto id = coordIdxToId.at(coordIdx);
        if (!idToCoord.contains(id)) {
          throw std::logic_error("Atom ID " + std::to_string(id) +
                                 " not found in idToCoord map.");
        }
        bool foundX = false;
        auto newX = std::numeric_limits<qc::fp>::max();
        bool foundY = false;
        auto newY = std::numeric_limits<qc::fp>::max();
        for (size_t j = 0; j < startsX.size(); j++) {
          if (std::abs(startsX[j] - idToCoord.at(id).first) < fpTolerance) {
            newX = endsX[j];
            foundX = true;
            break;
          }
        }
        if (!foundX) {
          // X coord is the same as before if no matching start is found.
          newX = idToCoord.at(id).first;
        }

        for (size_t j = 0; j < startsY.size(); j++) {
          if (std::abs(startsY[j] - idToCoord.at(id).second) < fpTolerance) {
            newY = endsY[j];
            foundY = true;
            break;
          }
        }
        if (!foundY) {
          // Y coord is the same as before if no matching start is found.
          newY = idToCoord.at(id).second;
        }
        opString += prefix + "move (" + navizNumber(newX) + ", " +
                    navizNumber(newY) + ") atom" + std::to_string(id) + "\n";
        auto& coords = idToCoord.at(id);
        coords.first = newX;
        coords.second = newY;
      } else {
        // this is the target index -> update coordIdxToId
        const auto coordIdx = coordIndices[i];
        const auto prevCoordIdx = coordIndices[i - 1];
        if (!coordIdxToId.contains(prevCoordIdx)) {
          throw std::logic_error(
              "AodMove origin index " + std::to_string(prevCoordIdx) +
              " not found in coordIdxToId map during update.");
        }
        const auto id = coordIdxToId.at(prevCoordIdx);
        coordIdxToId.erase(prevCoordIdx);
        coordIdxToId[coordIdx] = id;
      }
    }
    // must be a gate
    // For visualization:
    // - All multi-qubit gates → cz
    // - All single-qubit gates → rz
  } else if (op->getNqubits() > 1) {
    opString += prefix + "cz {";
    const auto targets = op->getUsedQubits();
    const auto& [x, y] = idToCoord.at(coordIdxToId.at(*targets.begin()));
    for (const auto& coordIdx : targets) {
      const auto id = coordIdxToId.at(coordIdx);
      // A flying atom can sit beyond the grid radius. MQT NAViz compares
      // decimal positions exactly, so round the distance outwards.
      const auto& [otherX, otherY] = idToCoord.at(id);
      const auto distance = std::hypot(otherX - x, otherY - y);
      if (distance > playback.interaction) {
        playback.interaction =
            std::nextafter(distance, std::numeric_limits<qc::fp>::infinity());
      }
      opString += " atom" + std::to_string(id) + ",";
    }
    opString.pop_back();
    opString += "}\n";
  } else {
    // single qubit gate
    const auto coordIdx = op->getTargets().front();
    const auto id = coordIdxToId.at(coordIdx);
    opString += prefix + "rz 1 atom" + std::to_string(id) + "\n";
  }

  return opString;
}

std::string AnimationAtoms::getNAVizArchitectureString() const {
  const auto spacing = arch->getInterQubitDistance();
  const auto columns = arch->getNcolumns();
  const auto rows = arch->getNrows();
  const nlohmann::json zone = {
      {"id", "hybrid"},
      {"from", {-spacing, -spacing}},
      {"to", {(columns + 1) * spacing, (rows + 1) * spacing}},
  };
  nlohmann::json architecture = {
      {"version", 1},
      {"name", "Hybrid_" + arch->name},
      {"zones", {zone}},
      {"traps", nlohmann::json::array()},
  };
  playback.writeTo(architecture);
  for (size_t col = 0; col < columns; ++col) {
    for (size_t row = 0; row < rows; ++row) {
      const auto index = col + (row * columns);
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

} // namespace na
