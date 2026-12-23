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

#include "ir/operations/OpType.hpp"
#include "na/zoned/NativeGates.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <limits>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <spdlog/spdlog.h>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace na::zoned {
namespace {
using Json = nlohmann::json;

/// Reject unknown fields before reading the values in a JSON object.
void checkFields(const Json& object,
                 std::initializer_list<std::string_view> allowed) {
  if (!object.is_object()) {
    throw std::invalid_argument("Expected an architecture object.");
  }
  for (const auto& [key, value] : object.items()) {
    if (std::ranges::find(allowed, key) == allowed.end()) {
      throw std::invalid_argument("Unsupported architecture property: " + key);
    }
  }
}

/// Read a nonnegative integer without rounding or wrapping negative values.
auto unsignedInteger(const Json& object, const char* key, bool positive = false)
    -> std::size_t {
  if (!object.contains(key) || !object[key].is_number_integer() ||
      object[key] < (positive ? 1 : 0)) {
    throw std::invalid_argument(std::string(key) +
                                (positive ? " must be a positive integer."
                                          : " must be a nonnegative integer."));
  }
  return object[key].get<std::size_t>();
}

/// Reject non-finite values before JSON serialization turns them into null.
auto finiteNumber(double value) -> double {
  if (!std::isfinite(value)) {
    throw std::invalid_argument("Architecture values must be finite.");
  }
  return value;
}

/// MQT NAViz parses the prefixes true and false as Boolean literals.
auto identifier(std::string_view s) -> bool {
  constexpr std::string_view letters =
      "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_";
  return !s.empty() &&
         s.find_first_not_of("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLM"
                             "NOPQRSTUVWXYZ_") == s.npos &&
         letters.find(s.front()) != letters.npos && !s.starts_with("true") &&
         !s.starts_with("false");
}

/// Leave room for the global zone boundary and signed routing offsets.
void checkDimensions(const SLM& slm) {
  constexpr auto limit =
      static_cast<size_t>(std::numeric_limits<int64_t>::max());
  const auto fits = [](size_t origin, size_t count, size_t pitch) {
    return count > 0 && pitch > 0 && origin <= limit &&
           pitch <= (limit - origin) / count;
  };
  if (!fits(slm.location.first, slm.nCols, slm.siteSeparation.first) ||
      !fits(slm.location.second, slm.nRows, slm.siteSeparation.second) ||
      slm.nRows > limit / slm.nCols) {
    throw std::invalid_argument("SLM dimensions exceed the coordinate range.");
  }
}

/// Zoned trap coordinates are pairs of nonnegative whole micrometers.
auto isPosition(const nlohmann::json& point) -> bool {
  return point.is_array() && point.size() == 2 &&
         std::ranges::all_of(point, [](const auto& value) {
           return value.is_number_integer() && value >= 0;
         });
}
} // namespace

auto AOD::fromJSON(const Json& aodSpec) -> AOD {
  checkFields(aodSpec, {"id", "spacing", "rows", "columns"});
  AOD aod;
  aod.id = unsignedInteger(aodSpec, "id");
  aod.siteSeparation = unsignedInteger(aodSpec, "spacing", true);
  aod.nRows = unsignedInteger(aodSpec, "rows", true);
  aod.nCols = unsignedInteger(aodSpec, "columns", true);
  return aod;
}

auto SLM::fromJSON(const Json& slmSpec) -> SLM {
  checkFields(slmSpec, {"id", "origin", "rows", "columns", "spacing"});
  SLM slm;
  slm.id = unsignedInteger(slmSpec, "id");
  const auto positiveInteger = [](const nlohmann::json& value) {
    return value.is_number_integer() && value > 0;
  };
  if (!slmSpec.contains("spacing") || !slmSpec["spacing"].is_array() ||
      slmSpec["spacing"].size() != 2 ||
      !std::ranges::all_of(slmSpec["spacing"], positiveInteger)) {
    throw std::invalid_argument(
        "SLM site spacing requires two positive integers.");
  }
  slm.siteSeparation = slmSpec["spacing"];
  slm.nRows = unsignedInteger(slmSpec, "rows", true);
  slm.nCols = unsignedInteger(slmSpec, "columns", true);
  if (!slmSpec.contains("origin") || !isPosition(slmSpec["origin"])) {
    throw std::invalid_argument(
        "SLM location requires two nonnegative integers.");
  }
  slm.location = slmSpec["origin"];
  checkDimensions(slm);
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
    return finiteNumber(values[field].get<double>());
  };
  checkFields(spec.at("movement"), {"max_speed"});
  checkFields(spec.at("time"), {"load", "store", "ry", "rz", "cz", "unit"});
  checkFields(spec.at("distance"), {"interaction", "unit"});
  if (spec.at("time").at("unit") != "us" ||
      spec.at("distance").at("unit") != "um") {
    throw std::invalid_argument(
        "Zoned compilation requires time in us and distance in um.");
  }
  playback.maxSpeed = number("movement", "max_speed");
  playback.load = number("time", "load");
  playback.store = number("time", "store");
  playback.ry = number("time", "ry");
  playback.rz = number("time", "rz");
  playback.cz = number("time", "cz");
  playback.interaction = number("distance", "interaction");
  playback.validate();
  if (spec.contains("operation_duration")) {
    checkFields(spec.at("operation_duration"),
                {"atom_transfer", "rydberg_gate", "single_qubit_gate"});
    operationDurations = OperationDurations{
        .timeAtomTransfer = number("operation_duration", "atom_transfer"),
        .timeRydbergGate = number("operation_duration", "rydberg_gate"),
        .timeSingleQubitGate =
            number("operation_duration", "single_qubit_gate")};
  } else {
    SPDLOG_WARN("The architecture does not specify operation durations.");
  }
  if (spec.contains("operation_fidelity")) {
    checkFields(spec.at("operation_fidelity"),
                {"atom_transfer", "rydberg_gate", "single_qubit_gate"});
    operationFidelities = OperationFidelities{
        .fidelityRydbergGate = number("operation_fidelity", "rydberg_gate"),
        .fidelitySingleQubitGate =
            number("operation_fidelity", "single_qubit_gate"),
        .fidelityAtomTransfer = number("operation_fidelity", "atom_transfer")};
  } else {
    SPDLOG_WARN("The architecture does not specify operation fidelities.");
  }
  if (spec.contains("qubit_spec")) {
    checkFields(spec.at("qubit_spec"), {"T"});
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

auto Architecture::fromFile(const std::string& filename) -> Architecture {
  std::ifstream input(filename);
  if (!input) {
    throw std::invalid_argument("Cannot open architecture file: " + filename);
  }
  std::ostringstream contents;
  contents << input.rdbuf();
  if (input.bad() || contents.bad()) {
    throw std::invalid_argument("Cannot read architecture file: " + filename);
  }
  return fromString(contents.str());
}

auto Architecture::fromString(std::string_view json) -> Architecture try {
  // A repeated key can silently replace a gate restriction or an array.
  std::vector<std::set<std::string>> fields;
  const auto checkKeys = [&](int, Json::parse_event_t event,
                             const Json& value) {
    if (event == Json::parse_event_t::object_start) {
      fields.emplace_back();
    } else if (event == Json::parse_event_t::object_end) {
      fields.pop_back();
    } else if (event == Json::parse_event_t::key &&
               !fields.back().insert(value.get<std::string>()).second) {
      throw std::invalid_argument("Duplicate architecture property: " +
                                  value.get<std::string>());
    }
    return true;
  };
  return fromJSON(Json::parse(json, checkKeys));
} catch (const Json::exception& e) {
  throw std::invalid_argument("Invalid architecture JSON: " +
                              std::string(e.what()));
}

auto Architecture::fromJSON(const Json& json) -> Architecture try {
  checkFields(json,
              {"version", "name", "storage", "array_pairs", "zones", "aods",
               "native_gates", "operation_duration", "operation_fidelity",
               "qubit_spec", "movement", "time", "distance"});
  if (unsignedInteger(json, "version") != 1) {
    throw std::invalid_argument(
        "Unsupported architecture version. Expected 1.");
  }
  Architecture arch;
  arch.readSettings(json);
  for (const auto* key : {"storage", "array_pairs", "zones"}) {
    if (!json.contains(key) || !json[key].is_array() || json[key].empty()) {
      throw std::invalid_argument(
          std::string("Zoned compilation requires a nonempty array: ") + key);
    }
  }
  for (const auto& zone : json["zones"]) {
    checkFields(zone, {"id", "role", "from", "to"});
    if (zone.at("role") != "cz") {
      throw std::invalid_argument("Zoned compilation requires CZ zones.");
    }
    const auto& a = zone.at("from");
    const auto& b = zone.at("to");
    if (!isPosition(a) || !isPosition(b)) {
      throw std::invalid_argument(
          "Each CZ zone requires minimum and maximum coordinates.");
    }
    arch.rydbergZones.push_back(
        {zone.at("id").get<std::string>(), a[0], a[1], b[0], b[1]});
  }
  for (const auto& spec : json["storage"]) {
    arch.storageZones.emplace_back(std::make_unique<SLM>(SLM::fromJSON(spec)));
  }
  for (const auto& pair : json["array_pairs"]) {
    checkFields(pair, {"id", "arrays"});
    const auto& arrays = pair.at("arrays");
    if (!arrays.is_array() || arrays.size() != 2) {
      throw std::invalid_argument("An array pair requires two arrays.");
    }
    std::optional<std::size_t> id;
    if (pair.contains("id")) {
      id = unsignedInteger(pair, "id");
    }
    arch.addPair(SLM::fromJSON(arrays.front()), SLM::fromJSON(arrays.back()),
                 id);
  }
  if (json.contains("aods")) {
    if (!json["aods"].is_array()) {
      throw std::invalid_argument("AOD configuration must be an array.");
    }
    for (const auto& aod : json["aods"]) {
      arch.aods.emplace_back(std::make_unique<AOD>(AOD::fromJSON(aod)));
    }
  }
  arch.validate();
  arch.preprocessing();
  return arch;
} catch (const Json::exception& e) {
  throw std::invalid_argument("Invalid architecture field: " +
                              std::string(e.what()));
}

void Architecture::validate() const {
  if (rydbergZones.empty()) {
    throw std::invalid_argument("Zoned compilation requires a CZ zone.");
  }
  std::set<std::string_view> names;
  for (const auto& zone : rydbergZones) {
    if (zone.minX > zone.maxX || zone.minY > zone.maxY) {
      throw std::invalid_argument("Reversed CZ zone bounds: " + zone.name);
    }
    const std::string_view id = zone.name;
    const bool atomName = id.starts_with("atom") && id.size() > 4 &&
                          id.find_first_not_of("0123456789", 4) == id.npos;
    if (!identifier(id) || atomName || id == GlobalZone::name ||
        !names.insert(id).second) {
      throw std::invalid_argument(
          "Invalid, reserved or duplicate CZ zone name: " + zone.name);
    }
  }
  std::set<std::size_t> arrays, pairs, devices;
  const auto checkId = [](auto& ids, const std::size_t id, const char* kind) {
    if (!ids.insert(id).second) {
      throw std::invalid_argument(std::string("Duplicate ") + kind +
                                  " ID: " + std::to_string(id));
    }
  };
  for (const auto& slm : storageZones) {
    checkDimensions(*slm);
    checkId(arrays, slm->id, "array");
  }
  for (const auto& aod : aods) {
    if (aod->nRows == 0 || aod->nCols == 0 || aod->siteSeparation == 0) {
      throw std::invalid_argument(
          "AOD dimensions and spacing must be positive.");
    }
    checkId(devices, aod->id, "AOD");
  }
  for (const auto& pair : entanglementZones) {
    const auto& [left, right] = *pair;
    checkDimensions(left);
    checkDimensions(right);
    checkId(arrays, left.id, "array");
    checkId(arrays, right.id, "array");
    if (left.entanglementId_) {
      checkId(pairs, *left.entanglementId_, "array pair");
    }
  }
  validateGeometry();
}

auto Architecture::toFile(const std::string& filename) const -> void {
  const auto json = toString();
  std::ofstream file(filename);
  file << json;
  file.close();
  if (!file) {
    throw std::runtime_error("Cannot write architecture file: " + filename);
  }
}

auto Architecture::toJSON() const -> Json {
  if (storageZones.empty() || entanglementZones.empty()) {
    throw std::runtime_error(
        "Cannot export an architecture without storage and paired arrays.");
  }
  validate();
  Json result = {
      {"version", 1},
      {"name", name},
      {"storage", Json::array()},
      {"array_pairs", Json::array()},
      {"zones", Json::array()},
  };
  playback.writeTo(result);
  const auto array = [](const SLM& slm) -> Json {
    return {{"id", slm.id},
            {"origin", slm.location},
            {"rows", slm.nRows},
            {"columns", slm.nCols},
            {"spacing", slm.siteSeparation}};
  };
  for (const auto& slm : storageZones) {
    result["storage"].push_back(array(*slm));
  }
  for (const auto& pair : entanglementZones) {
    Json entry = {{"arrays", {array(pair->front()), array(pair->back())}}};
    if (const auto id = pair->front().entanglementId_) {
      entry["id"] = *id;
    }
    result["array_pairs"].push_back(std::move(entry));
  }
  for (const auto& zone : rydbergZones) {
    result["zones"].push_back({{"id", zone.name},
                               {"role", "cz"},
                               {"from", {zone.minX, zone.minY}},
                               {"to", {zone.maxX, zone.maxY}}});
  }
  if (nativeGates) {
    auto& gates = result["native_gates"];
    gates["cz"] = nativeGates->cz;
    for (const auto gate : nativeGates->global) {
      gates["global"].push_back(qc::toString(gate));
    }
    for (const auto gate : nativeGates->local) {
      gates["local"].push_back(qc::toString(gate));
    }
  }
  for (const auto& aod : aods) {
    result["aods"].push_back({{"id", aod->id},
                              {"rows", aod->nRows},
                              {"columns", aod->nCols},
                              {"spacing", aod->siteSeparation}});
  }
  const auto calibration = [](double rydberg, double single,
                              double transfer) -> Json {
    return {{"rydberg_gate", finiteNumber(rydberg)},
            {"single_qubit_gate", finiteNumber(single)},
            {"atom_transfer", finiteNumber(transfer)}};
  };
  if (operationDurations) {
    result["operation_duration"] =
        calibration(operationDurations->timeRydbergGate,
                    operationDurations->timeSingleQubitGate,
                    operationDurations->timeAtomTransfer);
  }
  if (operationFidelities) {
    result["operation_fidelity"] =
        calibration(operationFidelities->fidelityRydbergGate,
                    operationFidelities->fidelitySingleQubitGate,
                    operationFidelities->fidelityAtomTransfer);
  }
  if (qubitT1) {
    result["qubit_spec"] = {{"T", finiteNumber(*qubitT1)}};
  }
  return result;
}

auto Architecture::toString() const -> std::string {
  return toJSON().dump(2) + "\n";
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

void Architecture::validateCZLayer(const Placement& placement,
                                   std::span<const QubitPair> gates) const {
  // All entanglement traps lie in a CZ zone and all storage traps lie outside.
  struct Atom {
    std::size_t x;
    std::size_t y;
    std::size_t qubit;
  };
  std::vector<Atom> atoms;
  for (std::size_t q = 0; q < placement.size(); ++q) {
    const auto& [slm, row, col] = placement[q];
    if (slm.get().isEntanglement()) {
      const auto [x, y] = exactSLMLocation(slm, row, col);
      atoms.push_back({x, y, q});
    }
  }
  std::vector<std::size_t> partner(placement.size(), placement.size());
  for (const auto& [a, b] : gates) {
    partner.at(a) = b;
    partner.at(b) = a;
  }

  // Only compare atoms in the same vertical strip of width one radius.
  std::ranges::sort(atoms, {}, &Atom::x);
  std::size_t pairs = 0;
  for (std::size_t i = 0; i < atoms.size(); ++i) {
    const auto& a = atoms[i];
    for (std::size_t j = i + 1; j < atoms.size(); ++j) {
      const auto& b = atoms[j];
      const auto dx = static_cast<double>(b.x - a.x);
      if (dx > playback.interaction) {
        break;
      }
      const auto dy =
          static_cast<double>(std::max(a.y, b.y) - std::min(a.y, b.y));
      if (std::hypot(dx, dy) <= playback.interaction) {
        if (partner[a.qubit] != b.qubit) {
          throw std::invalid_argument("CZ pulse would also couple qubits " +
                                      std::to_string(a.qubit) + " and " +
                                      std::to_string(b.qubit) + ".");
        }
        ++pairs;
      }
    }
  }
  if (pairs != gates.size()) {
    throw std::invalid_argument(
        "CZ pulse does not reach every scheduled pair.");
  }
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
      const auto delta = [](std::size_t x, std::size_t y) {
        return static_cast<double>(std::max(x, y) - std::min(x, y));
      };
      if (cz && std::hypot(delta(a.first, b.first), delta(a.second, b.second)) >
                    playback.interaction) {
        throw std::invalid_argument(
            "Paired sites exceed the interaction radius.");
      }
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
