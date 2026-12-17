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
#include <functional>
#include <limits>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <ranges>
#include <span>
#include <spdlog/spdlog.h>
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

void Architecture::readSettings(const nlohmann::json& spec) {
  if (!spec.contains("name") || !spec["name"].is_string()) {
    throw std::invalid_argument("The architecture requires a name.");
  }
  name = spec["name"];
  if (spec.contains("native_gates")) {
    nativeGates = NativeGates::fromJSON(spec["native_gates"]);
  }
  const auto number = [&](const char* block, const char* field) {
    const auto& values = spec.at(block);
    if (!values.contains(field) || !values[field].is_number()) {
      throw std::invalid_argument(std::string(block) + "." + field +
                                  " must be a number.");
    }
    return values[field].get<double>();
  };
  if (spec.contains("operation_duration")) {
    operationDurations = OperationDurations{
        .timeAtomTransfer = number("operation_duration", "atom_transfer"),
        .timeRydbergGate = number("operation_duration", "rydberg_gate"),
        .timeSingleQubitGate =
            number("operation_duration", "single_qubit_gate")};
  } else {
    SPDLOG_WARN("The architecture does not specify operation durations.");
  }
  if (spec.contains("operation_fidelity")) {
    operationFidelities = OperationFidelities{
        .fidelityRydbergGate = number("operation_fidelity", "rydberg_gate"),
        .fidelitySingleQubitGate =
            number("operation_fidelity", "single_qubit_gate"),
        .fidelityAtomTransfer = number("operation_fidelity", "atom_transfer")};
  } else {
    SPDLOG_WARN("The architecture does not specify operation fidelities.");
  }
  if (spec.contains("qubit_spec")) {
    qubitT1 = number("qubit_spec", "T");
  } else {
    SPDLOG_WARN("The architecture does not specify a qubit T1 time.");
  }
}

void Architecture::addPair(SLM left, SLM right,
                           const std::optional<std::size_t> id) {
  auto& pair =
      *entanglementZones.emplace_back(std::make_unique<std::array<SLM, 2>>(
          std::array<SLM, 2>{std::move(left), std::move(right)}));
  for (auto& slm : pair) {
    slm.entanglementId_ = id;
    slm.entanglementZone_ = &pair;
  }
}

auto Architecture::fromJSON(const nlohmann::json& json) -> Architecture {
  Architecture arch;
  arch.readSettings(json);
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
    arch.rydbergZones.push_back({getRydbergZoneName(arch.rydbergZones.size()),
                                 range[0][0], range[0][1], range[1][0],
                                 range[1][1]});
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
  if (!json.contains("entanglement_zones") ||
      !json["entanglement_zones"].is_array()) {
    throw std::invalid_argument("Entanglement zones must be an array.");
  }
  for (const auto& zone : json["entanglement_zones"]) {
    if (!zone.contains("slms") || !zone["slms"].is_array() ||
        zone["slms"].size() != 2) {
      throw std::invalid_argument("An entanglement zone requires two arrays.");
    }
    std::optional<std::size_t> id;
    if (zone.contains("zone_id")) {
      const auto& value = zone["zone_id"];
      if (!value.is_number_integer() || value < 0) {
        throw std::invalid_argument(
            "Entanglement zone ID must be a nonnegative integer.");
      }
      id = value.get<std::size_t>();
    }
    const auto& arrays = zone["slms"];
    arch.addPair(SLM::fromJSON(arrays.front()), SLM::fromJSON(arrays.back()),
                 id);
  }
  if (!json.contains("aods") || !json["aods"].is_array()) {
    throw std::invalid_argument("AOD configuration must be an array.");
  }
  for (const auto& aod : json["aods"]) {
    arch.aods.emplace_back(std::make_unique<AOD>(AOD::fromJSON(aod)));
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
  if (storageZones.empty() || entanglementZones.empty()) {
    throw std::invalid_argument(
        "The architecture requires storage and paired arrays.");
  }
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
      if (cz && std::ranges::none_of(rydbergZones, [&](const auto& range) {
            return range.contains(a) && range.contains(b);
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
    if (cz && std::ranges::any_of(rydbergZones, [&](const auto& range) {
          return intersects(x, dx, storage->nCols, range.minX, range.maxX) &&
                 intersects(y, dy, storage->nRows, range.minY, range.maxY);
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
