/*
 * Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
 * Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
 * All rights reserved.
 *
 * SPDX-License-Identifier: MIT
 *
 * Licensed under the MIT License
 */

#include "na/zoned/Architecture.hpp"

#include "na/zoned/NativeGates.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <functional>
#include <iostream>
#include <istream>
#include <iterator>
#include <limits>
#include <memory>
#include <nlohmann/json.hpp>
#include <ranges>
#include <span>
#include <spdlog/spdlog.h>
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace na::zoned {
namespace {
auto isPosition(const nlohmann::json& point) -> bool {
  return point.is_array() && point.size() == 2 &&
         std::ranges::all_of(point, [](const auto& value) {
           return value.is_number_integer() && value >= 0;
         });
}
} // namespace

auto AOD::fromJSON(nlohmann::json aodSpec) -> AOD {
  AOD aod;
  if (aodSpec.contains("id")) {
    if (aodSpec["id"].is_number()) {
      aod.id = aodSpec["id"];
    } else {
      throw std::invalid_argument(
          "AOD id must be a number in architecture spec");
    }
  } else {
    throw std::invalid_argument("AOD id is missed in architecture spec");
  }
  if (aodSpec.contains("site_separation")) {
    if (aodSpec["site_separation"].is_number()) {
      aod.siteSeparation = aodSpec["site_separation"];
    } else {
      throw std::invalid_argument(
          "AOD site separation must be a number in architecture spec");
    }
  } else {
    throw std::invalid_argument(
        "AOD site separation is missed in architecture spec");
  }
  if (aodSpec.contains("r")) {
    if (aodSpec["r"].is_number()) {
      aod.nRows = aodSpec["r"];
    } else {
      throw std::invalid_argument(
          "AOD row number must be a number in architecture spec");
    }
  } else {
    throw std::invalid_argument(
        "AOD row number is missed in architecture spec");
  }
  if (aodSpec.contains("c")) {
    if (aodSpec["c"].is_number()) {
      aod.nCols = aodSpec["c"];
    } else {
      throw std::invalid_argument(
          "AOD column number must be a number in architecture spec");
    }
  } else {
    throw std::invalid_argument(
        "AOD column number is missed in architecture spec");
  }
  return aod;
}

auto SLM::fromJSON(const nlohmann::json& slmSpec) -> SLM {
  SLM slm;
  if (!slmSpec.contains("id") || !slmSpec["id"].is_number_integer() ||
      slmSpec["id"] < 0) {
    throw std::invalid_argument("SLM ID must be a nonnegative integer.");
  }
  slm.id = slmSpec["id"];
  const auto positiveInteger = [](const nlohmann::json& value) {
    return value.is_number_integer() && value > 0;
  };
  if (!slmSpec.contains("site_separation") ||
      !slmSpec["site_separation"].is_array() ||
      slmSpec["site_separation"].size() != 2 ||
      !std::ranges::all_of(slmSpec["site_separation"], positiveInteger)) {
    throw std::invalid_argument(
        "SLM site spacing requires two positive integers.");
  }
  slm.siteSeparation = slmSpec["site_separation"];
  if (!slmSpec.contains("r") || !positiveInteger(slmSpec["r"]) ||
      !slmSpec.contains("c") || !positiveInteger(slmSpec["c"])) {
    throw std::invalid_argument(
        "SLM row and column counts must be positive integers.");
  }
  slm.nRows = slmSpec["r"];
  slm.nCols = slmSpec["c"];
  if (!slmSpec.contains("location") || !isPosition(slmSpec["location"])) {
    throw std::invalid_argument(
        "SLM location requires two nonnegative integers.");
  }
  slm.location = slmSpec["location"];
  // The global zone extends one pitch past the last trap. Routing uses
  // signed coordinates for offsets between traps.
  constexpr auto limit =
      static_cast<size_t>(std::numeric_limits<int64_t>::max());
  const auto fits = [](size_t origin, size_t count, size_t pitch) {
    return origin <= limit && pitch <= (limit - origin) / count;
  };
  if (!fits(slm.location.first, slm.nCols, slm.siteSeparation.first) ||
      !fits(slm.location.second, slm.nRows, slm.siteSeparation.second) ||
      slm.nRows > limit / slm.nCols) {
    throw std::invalid_argument("SLM dimensions exceed the coordinate range.");
  }
  return slm;
}

auto SLM::nearestSite(const size_t x, const size_t y) const -> Site {
  const auto index = [](size_t position, size_t origin, size_t pitch,
                        size_t count) {
    const auto offset = position - std::min(position, origin);
    return std::min(count - 1, (offset + pitch / 2) / pitch);
  };
  return {*this, index(y, location.second, siteSeparation.second, nRows),
          index(x, location.first, siteSeparation.first, nCols)};
}

auto SLM::operator==(const SLM& other) const -> bool {
  if (&other == this) {
    return true;
  }
  if (other.location != location) {
    return false;
  }
  if (other.nRows != nRows || other.nCols != nCols) {
    return false;
  }
  if (other.siteSeparation != siteSeparation) {
    return false;
  }
  if (other.entanglementZone_ != entanglementZone_) {
    return false;
  }
  return true;
}

auto Architecture::fromJSON(const nlohmann::json& json) -> Architecture {
  Architecture arch;
  // check if the name exists and is a string, otherwise throw an error
  // JSON Example:
  // "name": "My Super Cool Architecture"
  if (json.contains("name")) {
    if (json["name"].is_string()) {
      arch.name = json["name"];
    } else {
      throw std::invalid_argument("Architecture name must be a string");
    }
  } else {
    throw std::invalid_argument("Architecture name is missed in architecture "
                                "spec");
  }
  if (json.contains("native_gates")) {
    arch.nativeGates = NativeGates::fromJSON(json["native_gates"]);
  }
  // check if the operation's duration exists, otherwise print a warning
  // throw an error if the specification is invalid
  // JSON Example:
  // "operation_duration": {
  //   "rydberg_gate": 0.36,
  //   "single_qubit_gate": 52,
  //   "atom_transfer": 15
  // }
  if (json.contains("operation_duration")) {
    if (json["operation_duration"].is_object()) {
      arch.operationDurations = OperationDurations{};
      if (json["operation_duration"].contains("rydberg_gate")) {
        if (json["operation_duration"]["rydberg_gate"].is_number()) {
          arch.operationDurations->timeRydbergGate =
              json["operation_duration"]["rydberg_gate"];
        } else {
          throw std::invalid_argument(
              "Rydberg duration must be a number in architecture spec");
        }
      } else {
        throw std::invalid_argument(
            "Operation duration must contain data for 'rydberg_gate'");
      }
      if (json["operation_duration"].contains("atom_transfer")) {
        if (json["operation_duration"]["atom_transfer"].is_number()) {
          arch.operationDurations->timeAtomTransfer =
              json["operation_duration"]["atom_transfer"];
        } else {
          throw std::invalid_argument(
              "Atom transfer duration must be a number in architecture spec");
        }
      } else {
        throw std::invalid_argument(
            "Operation duration must contain data for 'atom_transfer'");
      }
      if (json["operation_duration"].contains("single_qubit_gate")) {
        if (json["operation_duration"]["single_qubit_gate"].is_number()) {
          arch.operationDurations->timeSingleQubitGate =
              json["operation_duration"]["single_qubit_gate"];
        } else {
          throw std::invalid_argument(
              "One qubit gate duration must be a number in architecture spec");
        }
      } else {
        throw std::invalid_argument(
            "Operation duration must contain data for 'single_qubit_gate'");
      }
    } else {
      throw std::invalid_argument(
          "Operation duration must be a dict in architecture spec");
    }
  } else {
    SPDLOG_WARN("Operation's duration is missed in architecture spec. "
                "Using default values.");
  }
  // check if the operation's fidelity exists, otherwise print a warning
  // throw an error if the specification is invalid
  // "operation_fidelity": {
  //   "rydberg_gate": 0.995,
  //   "single_qubit_gate": 0.9997,
  //   "atom_transfer": 0.999
  // }
  if (json.contains("operation_fidelity")) {
    if (json["operation_fidelity"].is_object()) {
      arch.operationFidelities = OperationFidelities{};
      if (json["operation_fidelity"].contains("rydberg_gate")) {
        if (json["operation_fidelity"]["rydberg_gate"].is_number()) {
          arch.operationFidelities->fidelityRydbergGate =
              json["operation_fidelity"]["rydberg_gate"];
        } else {
          throw std::invalid_argument("Two qubit gate fidelity must be a float "
                                      "in architecture spec");
        }
      } else {
        throw std::invalid_argument("Operation fidelity must contain data for "
                                    "'rydberg_gate'");
      }
      if (json["operation_fidelity"].contains("atom_transfer")) {
        if (json["operation_fidelity"]["atom_transfer"].is_number()) {
          arch.operationFidelities->fidelityAtomTransfer =
              json["operation_fidelity"]["atom_transfer"];
        } else {
          throw std::invalid_argument("Atom transfer fidelity must be a float "
                                      "in architecture spec");
        }
      } else {
        throw std::invalid_argument("Operation fidelity must contain data for "
                                    "'atom_transfer'");
      }
      if (json["operation_fidelity"].contains("single_qubit_gate")) {
        if (json["operation_fidelity"]["single_qubit_gate"].is_number()) {
          arch.operationFidelities->fidelitySingleQubitGate =
              json["operation_fidelity"]["single_qubit_gate"];
        } else {
          throw std::invalid_argument("One qubit gate fidelity must be a float "
                                      "in architecture spec");
        }
      } else {
        throw std::invalid_argument("Operation fidelity must contain data for "
                                    "'single_qubit_gate'");
      }
    } else {
      throw std::invalid_argument(
          "Operation fidelities must be a dict in architecture spec");
    }
  } else {
    SPDLOG_WARN("Operation's fidelity is missed in architecture spec. "
                "Using default values.");
  }
  // check if the qubit's T1 time exists, otherwise print a warning
  // throw an error if the time is not a number
  // JSON Example:
  // "qubit_spec": {
  //   "T": 1.5e6
  // }
  if (json.contains("qubit_spec")) {
    if (json["qubit_spec"].is_object()) {
      if (json["qubit_spec"].contains("T")) {
        if (json["qubit_spec"]["T"].is_number()) {
          arch.qubitT1 = json["qubit_spec"]["T"];
        } else {
          throw std::invalid_argument("The qubit's T1 time must be a number in "
                                      "architecture spec");
        }
      } else {
        throw std::invalid_argument("The qubit spec must contain T1 time");
      }
    } else {
      throw std::invalid_argument(
          "The qubit spec must be a dict in architecture spec");
    }
  } else {
    SPDLOG_WARN(
        "The qubit spec is missed in architecture spec. Using default values.");
  }
  if (!json.contains("rydberg_range") || !json["rydberg_range"].is_array() ||
      json["rydberg_range"].empty()) {
    throw std::invalid_argument("Specify at least one Rydberg range.");
  }
  for (const auto& range : json["rydberg_range"]) {
    if (!range.is_array() || range.size() != 2 || !isPosition(range[0]) ||
        !isPosition(range[1]) || range[0][0] > range[1][0] ||
        range[0][1] > range[1][1]) {
      throw std::invalid_argument(
          "Each Rydberg range requires minimum and maximum coordinates.");
    }
    arch.rydbergRangeMinX.emplace_back(range[0][0]);
    arch.rydbergRangeMinY.emplace_back(range[0][1]);
    arch.rydbergRangeMaxX.emplace_back(range[1][0]);
    arch.rydbergRangeMaxY.emplace_back(range[1][1]);
  }
  if (!json.contains("storage_zones") || !json["storage_zones"].is_array()) {
    throw std::invalid_argument(
        "Storage zone configuration must be an array in architecture spec");
  }
  for (const auto& zone : json["storage_zones"]) {
    if (!zone.contains("slms") || !zone["slms"].is_array()) {
      throw std::invalid_argument(
          "Storage zone configuration must contain an array of slms");
    }
    for (const auto& spec : zone["slms"]) {
      arch.storageZones.emplace_back(
          std::make_unique<SLM>(SLM::fromJSON(spec)));
    }
  }
  if (arch.storageZones.empty()) {
    throw std::invalid_argument(
        "The architecture requires at least one storage array.");
  }
  // check if the entanglement zones exist and are valid, otherwise throw an
  // error
  // JSON Example:
  // "entanglement_zones": [
  //   {
  //     "zone_id": 0,
  //     "slms": [
  //       {
  //         "id": 1,
  //         "site_separation": [
  //           12,
  //           10
  //         ],
  //         "r": 4,
  //         "c": 4,
  //         "location": [
  //           5,
  //           70
  //         ]
  //       },
  //       {
  //         "id": 2,
  //         "site_separation": [
  //           12,
  //           10
  //         ],
  //         "r": 4,
  //         "c": 4,
  //         "location": [
  //           7,
  //           70
  //         ]
  //       }
  //     ],
  //     "offset": [
  //       5,
  //       70
  //      ],
  //     "dimension": [
  //       50,
  //       40
  //     ]
  //   }
  // ]
  if (json.contains("entanglement_zones")) {
    if (json["entanglement_zones"].is_array()) {
      if (!json["entanglement_zones"].empty()) {
        for (const auto& zone : json["entanglement_zones"]) {
          if (zone.contains("slms") && zone["slms"].is_array()) {
            if (zone["slms"].size() != 2) {
              throw std::invalid_argument("entanglement zone must contain two "
                                          "slms in architecture spec");
            }
            auto& slmPair = *arch.entanglementZones.emplace_back(
                std::make_unique<std::array<SLM, 2>>(
                    std::array<SLM, 2>{SLM::fromJSON(zone["slms"].front()),
                                       SLM::fromJSON(zone["slms"].back())}));
            for (auto& slm : slmPair) {
              slm.entanglementId_ = zone["zone_id"];
              slm.entanglementZone_ = &slmPair;
            }
          } else {
            throw std::invalid_argument("Entanglement zone configuration must "
                                        "contain an array of slms");
          }
        }
      } else {
        throw std::invalid_argument("Entanglement zone configuration must "
                                    "contain at least one zone in architecture "
                                    "spec");
      }
    } else {
      throw std::invalid_argument(
          "Entanglement zone configuration must be an array in architecture "
          "spec");
    }
  } else {
    throw std::invalid_argument(
        "Entanglement zone configuration is missed in architecture spec");
  }
  // check if the AODs exist and are valid, otherwise throw an error
  // JSON Example:
  // "aods": [
  //   {
  //     "id": 0,
  //     "site_separation": 2,
  //     "r": 20,
  //     "c": 20
  //   }
  // ]
  if (json.contains("aods")) {
    if (json["aods"].is_array()) {
      for (const auto& aodSpec : json["aods"]) {
        arch.aods.emplace_back(std::make_unique<AOD>(AOD::fromJSON(aodSpec)));
      }
    } else {
      throw std::invalid_argument(
          "AOD configuration must be an array in architecture spec");
    }
  } else {
    throw std::invalid_argument("AOD is missed in architecture spec");
  }
  arch.validateGeometry();
  arch.preprocessing();
  return arch;
}

auto Architecture::getGlobalZone() const -> GlobalZone {
  if (storageZones.empty() && entanglementZones.empty()) {
    throw std::runtime_error("An empty architecture has no global zone.");
  }
  GlobalZone bounds{.minX = std::numeric_limits<std::size_t>::max(),
                    .minY = std::numeric_limits<std::size_t>::max(),
                    .maxX = 0,
                    .maxY = 0};
  const auto includeSLM = [&bounds](const SLM& slm) {
    const auto& [x, y] = slm.location;
    const auto& [dx, dy] = slm.siteSeparation;
    bounds.minX = std::min(bounds.minX, x);
    bounds.minY = std::min(bounds.minY, y);
    bounds.maxX = std::max(bounds.maxX, x + dx * slm.nCols);
    bounds.maxY = std::max(bounds.maxY, y + dy * slm.nRows);
  };
  for (const auto& slm : storageZones) {
    includeSLM(*slm);
  }
  for (const auto& zone : entanglementZones) {
    for (const auto& slm : *zone) {
      includeSLM(slm);
    }
  }
  return bounds;
}

auto Architecture::exportNAVizMachine() const -> std::string {
  std::stringstream ss;
  ss << "name: \"" << name << "\"\n";
  ss << "movement {\n    max_speed: 30\n}\n";
  ss << "time {\n    load: 1\n    store: 1\n    ry: 1\n    rz: 1\n    cz: 1\n  "
        "  unit: \"us\"\n}\n";
  ss << "distance {\n    interaction: 10\n    unit: \"um\"\n}\n";
  const auto writeZone = [&ss](const auto& zoneName, std::size_t minX,
                               std::size_t minY, std::size_t maxX,
                               std::size_t maxY) {
    ss << "zone " << zoneName << " {\n    from: (" << minX << ", " << minY
       << ")\n    to: (" << maxX << ", " << maxY << ")\n}\n";
  };
  for (std::size_t i = 0; i < rydbergRangeMinX.size(); ++i) {
    writeZone(getRydbergZoneName(i), rydbergRangeMinX.at(i),
              rydbergRangeMinY.at(i), rydbergRangeMaxX.at(i),
              rydbergRangeMaxY.at(i));
  }
  const auto [minX, minY, maxX, maxY] = getGlobalZone();
  writeZone(GlobalZone::name, minX, minY, maxX, maxY);
  // Generate traps for storage slms
  for (const auto& slm : storageZones) {
    for (std::size_t row = 0; row < slm->nRows; ++row) {
      for (std::size_t col = 0; col < slm->nCols; ++col) {
        const auto& [x, y] = exactSLMLocation(*slm, row, col);
        ss << "trap trap" << slm->id << "_" << row << "_" << col << " {\n";
        ss << "    position: (" << x << ", " << y << ")\n";
        ss << "}\n";
      }
    }
  }
  // do the same for entanglement slms
  for (const auto& zone : entanglementZones) {
    for (const auto& slm : *zone) {
      for (std::size_t row = 0; row < slm.nRows; ++row) {
        for (std::size_t col = 0; col < slm.nCols; ++col) {
          const auto& [x, y] = exactSLMLocation(slm, row, col);
          ss << "trap trap" << slm.id << "_" << row << "_" << col << " {\n";
          ss << "    position: (" << x << ", " << y << ")\n";
          ss << "}\n";
        }
      }
    }
  }
  return ss.str();
}

auto Architecture::getStorageCapacity() const -> size_t {
  size_t capacity = 0;
  for (const auto& slm : storageZones) {
    capacity += slm->nRows * slm->nCols;
  }
  return capacity;
}

auto Architecture::makeInitialPlacement(const size_t nQubits) const
    -> Placement {
  if (nQubits == 0) {
    return {};
  }
  const auto capacity = getStorageCapacity();
  if (nQubits > capacity) {
    throw std::invalid_argument("Cannot place " + std::to_string(nQubits) +
                                " qubits on " + std::to_string(capacity) +
                                " storage sites.");
  }
  const bool reverseRows =
      !entanglementZones.empty() &&
      storageZones.front()->location.second <
          entanglementZones.front()->front().location.second;
  Placement placement;
  placement.reserve(nQubits);
  for (const auto& slm : storageZones) {
    const auto count =
        std::min(nQubits - placement.size(), slm->nRows * slm->nCols);
    for (size_t site = 0; site < count; ++site) {
      const auto row = site / slm->nCols;
      placement.emplace_back(*slm, reverseRows ? slm->nRows - 1 - row : row,
                             site % slm->nCols);
    }
  }
  return placement;
}

auto Architecture::resolveInitialPlacement(
    std::span<const SiteAddress> addresses) const -> Placement {
  std::unordered_map<size_t, const SLM*> slms;
  const auto registerSLM = [&slms](const SLM& slm) {
    const auto [it, inserted] = slms.try_emplace(slm.id, &slm);
    if (!inserted) {
      it->second = nullptr; // The ID identifies more than one SLM.
    }
  };
  for (const auto& slm : storageZones) {
    registerSLM(*slm);
  }
  for (const auto& zone : entanglementZones) {
    for (const auto& slm : *zone) {
      registerSLM(slm);
    }
  }

  Placement placement;
  placement.reserve(addresses.size());
  std::unordered_set<std::pair<size_t, size_t>> occupied;
  occupied.reserve(addresses.size());
  for (const auto& [id, row, column] : addresses) {
    const auto it = slms.find(id);
    if (it == slms.end()) {
      throw std::invalid_argument("Unknown SLM ID " + std::to_string(id) + ".");
    }
    if (it->second == nullptr) {
      throw std::invalid_argument("Ambiguous SLM ID " + std::to_string(id) +
                                  ".");
    }
    const auto& slm = *it->second;
    if (!isValidSLMPosition(slm, row, column)) {
      throw std::invalid_argument("Site (" + std::to_string(row) + ", " +
                                  std::to_string(column) + ") is outside SLM " +
                                  std::to_string(id) + ".");
    }
    const auto position = exactSLMLocation(slm, row, column);
    if (!occupied.insert(position).second) {
      throw std::invalid_argument("Multiple qubits occupy position (" +
                                  std::to_string(position.first) + ", " +
                                  std::to_string(position.second) + ").");
    }
    placement.emplace_back(slm, row, column);
  }
  return placement;
}

auto Architecture::resolveStoragePlacement(
    std::span<const SiteAddress> addresses) const -> Placement {
  auto placement = resolveInitialPlacement(addresses);
  for (const auto& [slm, row, col] : placement) {
    if (slm.get().isEntanglement()) {
      throw std::invalid_argument(
          "Initial placement requires storage sites. SLM " +
          std::to_string(slm.get().id) + " is in an entanglement zone.");
    }
  }
  return placement;
}

auto Architecture::isValidSLMPosition(const SLM& slm, const std::size_t r,
                                      const std::size_t c) const -> bool {
  return r < slm.nRows && c < slm.nCols;
}

auto Architecture::exactSLMLocation(const SLM& slm, const std::size_t r,
                                    const std::size_t c) const
    -> std::pair<std::size_t, std::size_t> {
  assert(isValidSLMPosition(slm, r, c));
  return {(slm.siteSeparation.first * c) + slm.location.first,
          (slm.siteSeparation.second * r) + slm.location.second};
}

void Architecture::validateGeometry() const {
  using Position = std::pair<size_t, size_t>;
  const bool cz = !nativeGates || nativeGates->cz;
  const auto ranges = std::views::iota(size_t{0}, rydbergRangeMinX.size());
  const auto contains = [&](size_t i, const Position& p) {
    return rydbergRangeMinX[i] <= p.first && p.first <= rydbergRangeMaxX[i] &&
           rydbergRangeMinY[i] <= p.second && p.second <= rydbergRangeMaxY[i];
  };
  std::unordered_set<Position> positions;
  const auto insert = [&](const Position& p) {
    if (!positions.insert(p).second) {
      throw std::invalid_argument("SLM arrays share site (" +
                                  std::to_string(p.first) + ", " +
                                  std::to_string(p.second) + ").");
    }
  };
  for (const auto& zone : entanglementZones) {
    const auto& [left, right] = *zone;
    if (left.nRows != right.nRows || left.nCols != right.nCols) {
      throw std::invalid_argument(
          "Paired arrays must have matching row and column counts.");
    }
    for (const auto& [slm, row, col] : left.sites()) {
      const auto a = exactSLMLocation(slm, row, col);
      const auto b = exactSLMLocation(right, row, col);
      insert(a);
      insert(b);
      if (cz && std::ranges::none_of(ranges, [&](size_t i) {
            return contains(i, a) && contains(i, b);
          })) {
        throw std::invalid_argument("Paired traps must share a CZ zone.");
      }
    }
  }
  // Check the last grid line at or before the upper bound. This avoids
  // enumerating a large storage array and permits zones between grid lines.
  const auto intersects = [](size_t origin, size_t pitch, size_t count,
                             size_t low, size_t high) {
    return high >= origin &&
           origin + std::min(count - 1, (high - origin) / pitch) * pitch >= low;
  };
  for (const auto& storage : storageZones) {
    const auto& [x, y] = storage->location;
    const auto& [dx, dy] = storage->siteSeparation;
    if (cz && std::ranges::any_of(ranges, [&](size_t i) {
          return intersects(x, dx, storage->nCols, rydbergRangeMinX[i],
                            rydbergRangeMaxX[i]) &&
                 intersects(y, dy, storage->nRows, rydbergRangeMinY[i],
                            rydbergRangeMaxY[i]);
        })) {
      throw std::invalid_argument("Storage traps must lie outside CZ zones.");
    }
    // CZ coverage already separates a single storage grid from all pairs.
    if (storageZones.size() > 1 || !cz) {
      for (const auto& [slm, row, col] : storage->sites()) {
        insert(exactSLMLocation(slm, row, col));
      }
    }
  }
}

auto Architecture::preprocessing() -> void {
  for (const auto& zone : entanglementZones) {
    for (const auto& slm : *zone) {
      auto& rows = entanglementToNearestStorageSite[slm];
      rows.reserve(slm.nRows);
      for (size_t row = 0; row < slm.nRows; ++row) {
        auto& sites = rows.emplace_back();
        sites.reserve(slm.nCols);
        for (size_t col = 0; col < slm.nCols; ++col) {
          const auto [x, y] = exactSLMLocation(slm, row, col);
          const auto distanceTo = [&](const Site& site) {
            const auto& [target, r, c] = site;
            return distance(slm, row, col, target, r, c);
          };
          auto nearest = storageZones.front()->nearestSite(x, y);
          for (const auto& other : storageZones | std::views::drop(1)) {
            const auto candidate = other->nearestSite(x, y);
            if (distanceTo(candidate) < distanceTo(nearest)) {
              nearest = candidate;
            }
          }
          sites.push_back(nearest);
        }
      }
    }
  }
}

auto Architecture::distance(const SLM& idx1, const std::size_t r1,
                            const std::size_t c1, const SLM& idx2,
                            const std::size_t r2, const std::size_t c2) const
    -> double {
  const auto& [x1, y1] = exactSLMLocation(idx1, r1, c1);
  const auto& [x2, y2] = exactSLMLocation(idx2, r2, c2);
  return std::hypot(static_cast<double>(x1) - static_cast<double>(x2),
                    static_cast<double>(y1) - static_cast<double>(y2));
}

auto Architecture::nearestStorageSite(const SLM& slm, const std::size_t r,
                                      const std::size_t c) const
    -> const Site& {
  return entanglementToNearestStorageSite.at(slm)[r][c];
}

auto Architecture::nearestEntanglementSite(
    const SLM& idx1, const std::size_t r1, const std::size_t c1,
    const SLM& idx2, const std::size_t r2, const std::size_t c2) const -> Site {
  auto [x1, y1] = exactSLMLocation(idx1, r1, c1);
  auto [x2, y2] = exactSLMLocation(idx2, r2, c2);
  // Anchor the window at the first atom in physical row order. This also
  // gives the same result when the operands belong to different arrays.
  if (std::tie(y2, x2) < std::tie(y1, x1)) {
    std::swap(x1, x2);
    std::swap(y1, y2);
  }
  // The shortest path along one axis must cover the distance between the
  // atoms plus a round trip to the array if both atoms lie on the same side.
  const auto travel = [](size_t a, size_t b, size_t start, size_t end) {
    const auto [lo, hi] = std::minmax(a, b);
    const auto gap = hi < start ? start - hi : (lo > end ? lo - end : 0);
    return static_cast<double>(hi - lo) + 2.0 * static_cast<double>(gap);
  };
  const SLM* nearest = nullptr;
  double best = std::numeric_limits<double>::max();
  for (const auto& zone : entanglementZones) {
    for (const auto& slm : *zone) {
      const auto [endX, endY] =
          exactSLMLocation(slm, slm.nRows - 1, slm.nCols - 1);
      const auto dx = travel(x1, x2, slm.location.first, endX);
      const auto dy = travel(y1, y2, slm.location.second, endY);
      const auto squared = dx * dx + dy * dy;
      if (squared < best) {
        best = squared;
        nearest = &slm;
      }
    }
  }
  assert(nearest != nullptr);
  return nearest->nearestSite(x1, y1);
}

auto Architecture::nearestEntanglementSiteDistance(
    const SLM& slm1, const std::size_t r1, const std::size_t c1,
    const SLM& slm2, const std::size_t r2, const std::size_t c2) const
    -> double {
  const auto [slm, row, col] =
      nearestEntanglementSite(slm1, r1, c1, slm2, r2, c2);
  const auto d1 = distance(slm1, r1, c1, slm, row, col);
  const auto d2 = distance(slm2, r2, c2, slm, row, col);
  const auto sameRow = exactSLMLocation(slm1, r1, c1).second ==
                       exactSLMLocation(slm2, r2, c2).second;
  return sameRow ? std::max(d1, d2) : d1 + d2;
}

auto Architecture::otherEntanglementSite(const SLM& slm, std::size_t r,
                                         std::size_t c) const -> Site {
  assert(slm.entanglementZone_);
  const auto& otherSLM = &slm.entanglementZone_->front() == &slm
                             ? slm.entanglementZone_->back()
                             : slm.entanglementZone_->front();
  assert(slm.nCols == otherSLM.nCols);
  assert(slm.nRows == otherSLM.nRows);
  return {otherSLM, r, c};
}
} // namespace na::zoned
