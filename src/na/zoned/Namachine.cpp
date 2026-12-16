/*
 * Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
 * Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
 * All rights reserved.
 *
 * SPDX-License-Identifier: MIT
 *
 * Licensed under the MIT License
 */

#include "ir/operations/OpType.hpp"
#include "na/zoned/Architecture.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <initializer_list>
#include <iomanip>
#include <locale>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace na::zoned {

namespace {
using Json = nlohmann::json;
using Position = std::pair<std::size_t, std::size_t>;

auto integer(std::string_view token) -> std::size_t {
  if (token.empty()) {
    throw std::invalid_argument("Expected a nonnegative integer.");
  }
  const auto point = token.find('.');
  if (point != token.npos &&
      token.find_first_not_of('0', point + 1) == token.npos) {
    token = token.substr(0, point);
  }
  std::size_t value = 0;
  const auto* end = token.data() + token.size();
  const auto [ptr, ec] = std::from_chars(token.data(), end, value);
  if (ec != std::errc{} || ptr != end) {
    throw std::invalid_argument("Expected a nonnegative integer, got '" +
                                std::string(token) + "'.");
  }
  return value;
}

// MQT NAViz reads playback decimals as fractions with two uint64_t components.
void checkPlaybackRange(std::string_view token) {
  std::string digits(token);
  if (const auto point = digits.find('.'); point != digits.npos) {
    digits.erase(digits.find_last_not_of('0') + 1);
    if (digits.size() - point - 1 > 19) {
      throw std::invalid_argument(
          "Decimal exceeds the MQT NAViz playback range.");
    }
    digits.erase(point, 1);
  }
  std::uint64_t numerator = 0;
  const auto* end = digits.data() + digits.size();
  const auto [ptr, ec] = std::from_chars(digits.data(), end, numerator);
  if (ec != std::errc{} || ptr != end || numerator == 0) {
    throw std::invalid_argument(
        "Expected a positive number in the MQT NAViz playback range.");
  }
}

auto scalar(std::string_view token) -> Json {
  if (token == "true" || token == "false") {
    return token == "true";
  }
  std::istringstream input{std::string(token)};
  input.imbue(std::locale::classic());
  double value = 0;
  const auto digits = token.substr(token.starts_with('-') ? 1 : 0);
  if (digits.empty() || digits.front() < '0' || digits.front() > '9' ||
      token.find_first_not_of("-0123456789.") != token.npos ||
      !(input >> value) || !input.eof() || !std::isfinite(value)) {
    throw std::invalid_argument("Expected a decimal number, got '" +
                                std::string(token) + "'.");
  }
  return value;
}

auto identifier(std::string_view s) -> bool {
  constexpr std::string_view letters =
      "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_";
  return !s.empty() &&
         s.find_first_not_of("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLM"
                             "NOPQRSTUVWXYZ_") == s.npos &&
         letters.find(s.front()) != letters.npos && !s.starts_with("true") &&
         !s.starts_with("false");
}

auto readPlayback(std::string_view token, std::string_view key) -> double;

/// Read the zoned subset of the MQT NAViz machine format.
class MachineReader {
  std::string_view input;

public:
  explicit MachineReader(std::string_view machine) : input(machine) {}

  auto next() -> std::string_view {
    constexpr std::string_view whitespace = " \t\r\n";
    constexpr std::string_view punctuation = "{}():,";
    while (!input.empty()) {
      input.remove_prefix(
          std::min(input.find_first_not_of(whitespace), input.size()));
      if (input.starts_with("//")) {
        const auto line = input.substr(0, input.find('\n'));
        input.remove_prefix(line.size());
      } else if (input.starts_with("/*")) {
        const auto end = input.find("*/", 2);
        if (end == std::string_view::npos) {
          throw std::invalid_argument("Unterminated machine comment.");
        }
        input.remove_prefix(end + 2);
      } else {
        break;
      }
    }
    if (input.empty()) {
      return {};
    }
    std::size_t length = 1;
    if (input.front() == '"') {
      const auto end = input.find('"', 1);
      if (end == std::string_view::npos) {
        throw std::invalid_argument("Unterminated machine string.");
      }
      length = end + 1;
    } else if (punctuation.find(input.front()) == std::string_view::npos) {
      length = std::min(input.find_first_of(" \t\r\n{}():,\"/"), input.size());
      if (length == 0) {
        throw std::invalid_argument("Unexpected '/' in machine description.");
      }
    }
    const auto token = input.substr(0, length);
    input.remove_prefix(length);
    return token;
  }

  auto expect(std::string_view value) -> void {
    const auto token = next();
    if (token != value) {
      throw std::invalid_argument("Expected '" + std::string(value) +
                                  "', got '" + std::string(token) + "'.");
    }
  }

  auto point() -> Json {
    expect("(");
    const auto x = integer(next());
    expect(",");
    const auto y = integer(next());
    expect(")");
    return Json::array({x, y});
  }

  auto gates() -> Json {
    expect("{");
    auto result = Json::array();
    auto token = next();
    while (token != "}") {
      if (!identifier(token)) {
        throw std::invalid_argument("Expected a native gate name.");
      }
      result.push_back(token);
      token = next();
      if (token != "}") {
        if (token != ",") {
          throw std::invalid_argument("Expected a comma between native gates.");
        }
        token = next();
        if (token == "}") {
          throw std::invalid_argument(
              "Expected a native gate after the comma.");
        }
      }
    }
    return result;
  }

  auto quoted() -> std::string {
    const auto token = next();
    if (token.size() < 2 || !token.starts_with('"') || !token.ends_with('"')) {
      throw std::invalid_argument("Expected a quoted string.");
    }
    return std::string(token.substr(1, token.size() - 2));
  }

  auto fields(std::initializer_list<std::string_view> allowed,
              bool playback = false) -> Json {
    expect("{");
    auto result = Json::object();
    for (auto key = next(); key != "}"; key = next()) {
      if (std::ranges::find(allowed, key) == allowed.end()) {
        throw std::invalid_argument("Unsupported machine property: " +
                                    std::string(key));
      }
      if (result.contains(key)) {
        throw std::invalid_argument("Duplicate machine property: " +
                                    std::string(key));
      }
      expect(":");
      auto& value = result[key];
      if (key == "origin" || key == "from" || key == "to" || key == "spacing") {
        value = point();
      } else if (key == "local" || key == "global") {
        value = gates();
      } else if (key == "role") {
        value = next();
      } else if (key == "unit") {
        value = quoted();
      } else {
        const auto token = next();
        if (key == "rows" || key == "columns" || key == "site_separation") {
          value = integer(token);
        } else if (playback) {
          value = readPlayback(token, key);
        } else {
          value = scalar(token);
        }
      }
    }
    return result;
  }
};

auto readArray(MachineReader& reader) -> SLM {
  const auto id = integer(reader.next());
  const auto fields = reader.fields({"origin", "rows", "columns", "spacing"});
  return SLM::fromJSON({{"id", id},
                        {"location", fields.at("origin")},
                        {"r", fields.at("rows")},
                        {"c", fields.at("columns")},
                        {"site_separation", fields.at("spacing")}});
}

// Write decimal notation accepted by MQT NAViz, including small calibrations.
auto decimal(double value) -> std::string {
  if (!std::isfinite(value)) {
    throw std::invalid_argument("Cannot write a non-finite machine value.");
  }
  const auto number = Json(value).dump();
  const auto exponent = number.find('e');
  if (exponent == number.npos) {
    return number;
  }
  const auto dot = number.find('.');
  const auto digits = dot < exponent ? static_cast<int>(exponent - dot - 1) : 0;
  std::ostringstream result;
  result.imbue(std::locale::classic());
  result << std::fixed
         << std::setprecision(
                std::max(0, digits - std::stoi(number.substr(exponent + 1))))
         << value;
  return result.str();
}

auto playbackDecimal(double value) -> std::string {
  auto token = decimal(value);
  checkPlaybackRange(token);
  return token;
}

auto readPlayback(std::string_view token, std::string_view key) -> double {
  checkPlaybackRange(token);
  const auto value = scalar(token).get<double>();
  try {
    static_cast<void>(playbackDecimal(value));
  } catch (const std::invalid_argument&) {
    throw std::invalid_argument("Rounding '" + std::string(key) +
                                "' exceeds the MQT NAViz playback range.");
  }
  return value;
}

} // namespace

auto Architecture::fromNamachineFile(const std::string& filename)
    -> Architecture {
  std::ifstream input(filename);
  if (!input) {
    throw std::invalid_argument("Cannot open machine file: " + filename);
  }
  std::ostringstream contents;
  contents << input.rdbuf();
  if (input.bad() || contents.bad()) {
    throw std::invalid_argument("Cannot read machine file: " + filename);
  }
  return fromNamachineString(contents.str());
}

auto Architecture::fromNamachineString(std::string_view machine) -> Architecture
    try {
  MachineReader reader(machine);
  std::set<std::string_view> seen;
  Architecture arch;
  auto& playback = arch.playback;
  Json spec = Json::object();
  for (auto key = reader.next(); !key.empty(); key = reader.next()) {
    if (key != "array_pair" && key != "zone" && key != "aod" &&
        !seen.insert(key).second) {
      throw std::invalid_argument("Duplicate machine field: " +
                                  std::string(key));
    }
    if (key == "name") {
      reader.expect(":");
      spec[key] = reader.quoted();
    } else if (key == "storage") {
      reader.expect("{");
      for (auto item = reader.next(); item != "}"; item = reader.next()) {
        if (item != "array") {
          throw std::invalid_argument("Expected a storage array.");
        }
        arch.storageZones.emplace_back(
            std::make_unique<SLM>(readArray(reader)));
      }
    } else if (key == "array_pair") {
      const auto token = reader.next();
      std::optional<std::size_t> id;
      if (token != "{") {
        id = integer(token);
        reader.expect("{");
      }
      reader.expect("array");
      auto first = readArray(reader);
      reader.expect("array");
      arch.addPair(std::move(first), readArray(reader), id);
      reader.expect("}");
    } else if (key == "zone") {
      const auto id = reader.next();
      const auto fields = reader.fields({"role", "from", "to"});
      if (fields.value("role", "") != "cz") {
        throw std::invalid_argument(
            "Zoned compilation requires CZ zones with role: cz. Re-export "
            "older trap-only machines from the original architecture.");
      }
      const auto a = fields.at("from").get<Position>();
      const auto b = fields.at("to").get<Position>();
      if (a.first > b.first || a.second > b.second) {
        throw std::invalid_argument("Reversed CZ zone bounds: " +
                                    std::string(id));
      }
      arch.rydbergZones.push_back(
          {std::string(id), a.first, a.second, b.first, b.second});
    } else if (key == "native_gates") {
      spec[key] = reader.fields({"cz", "local", "global"});
    } else if (key == "aod") {
      const auto id = integer(reader.next());
      const auto fields = reader.fields({"rows", "columns", "site_separation"});
      arch.aods.emplace_back(std::make_unique<AOD>(
          AOD::fromJSON({{"id", id},
                         {"r", fields.at("rows")},
                         {"c", fields.at("columns")},
                         {"site_separation", fields.at("site_separation")}})));
    } else if (key == "operation_duration" || key == "operation_fidelity") {
      spec[key] =
          reader.fields({"rydberg_gate", "single_qubit_gate", "atom_transfer"});
    } else if (key == "qubit_spec") {
      spec[key] = reader.fields({"T"});
    } else if (key == "movement") {
      playback.maxSpeed = reader.fields({"max_speed"}, true).at("max_speed");
    } else if (key == "time") {
      const auto fields =
          reader.fields({"load", "store", "ry", "rz", "cz", "unit"}, true);
      if (fields.at("unit") != "us") {
        throw std::invalid_argument("Zoned compilation requires time in us.");
      }
      playback.load = fields.at("load");
      playback.store = fields.at("store");
      playback.ry = fields.at("ry");
      playback.rz = fields.at("rz");
      playback.cz = fields.at("cz");
    } else if (key == "distance") {
      const auto fields = reader.fields({"interaction", "unit"}, true);
      if (fields.at("unit") != "um") {
        throw std::invalid_argument(
            "Zoned compilation requires distances in um.");
      }
      playback.interaction = fields.at("interaction");
    } else if (key == "trap") {
      throw std::invalid_argument(
          "Individual traps do not specify storage arrays, array pairs or "
          "native gate policy. Re-export the original zoned architecture.");
    } else {
      throw std::invalid_argument("Unsupported machine field: " +
                                  std::string(key));
    }
  }
  for (const auto* key : {"name", "storage", "movement", "time", "distance"}) {
    if (!seen.contains(key)) {
      throw std::invalid_argument(std::string("Missing machine field: ") + key);
    }
  }
  arch.readSettings(spec);
  arch.validateGeometry();
  arch.validateMachine();
  arch.preprocessing();
  return arch;
} catch (const Json::exception& e) {
  throw std::invalid_argument("Invalid machine field: " +
                              std::string(e.what()));
}

void Architecture::validateMachine() const {
  if (name.find('"') != std::string::npos) {
    throw std::invalid_argument("Machine names cannot contain a double quote.");
  }
  std::set<std::string_view> names;
  for (const auto& zone : rydbergZones) {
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
    checkId(arrays, slm->id, "array");
  }
  for (const auto& aod : aods) {
    checkId(devices, aod->id, "AOD");
  }
  for (const auto& pair : entanglementZones) {
    const auto& [left, right] = *pair;
    checkId(arrays, left.id, "array");
    checkId(arrays, right.id, "array");
    if (left.entanglementId_) {
      checkId(pairs, *left.entanglementId_, "array_pair");
    }
    if (nativeGates && !nativeGates->cz) {
      continue;
    }
    // Each axis offset varies linearly with its index. Its largest magnitude
    // occurs at an endpoint, and the two extrema meet at a grid corner.
    const auto maxOffset = [](std::size_t a, std::size_t b, std::size_t stepA,
                              std::size_t stepB, std::size_t count) {
      const auto delta = [](std::size_t x, std::size_t y) {
        return std::max(x, y) - std::min(x, y);
      };
      return std::max(delta(a, b),
                      delta(a + (count - 1) * stepA, b + (count - 1) * stepB));
    };
    const auto dx = maxOffset(left.location.first, right.location.first,
                              left.siteSeparation.first,
                              right.siteSeparation.first, left.nCols);
    const auto dy = maxOffset(left.location.second, right.location.second,
                              left.siteSeparation.second,
                              right.siteSeparation.second, left.nRows);
    if (std::hypot(static_cast<double>(dx), static_cast<double>(dy)) >
        playback.interaction) {
      throw std::invalid_argument(
          "Paired sites exceed the interaction radius.");
    }
  }
}

auto Architecture::toNamachineFile(const std::string& filename) const -> void {
  const auto machine = toNamachineString();
  std::ofstream file(filename);
  file << machine;
  file.close();
  if (!file) {
    throw std::runtime_error("Cannot write machine file: " + filename);
  }
}

auto Architecture::toNamachineString() const -> std::string {
  if (storageZones.empty() || entanglementZones.empty()) {
    throw std::runtime_error(
        "Cannot export a machine without storage and paired arrays.");
  }
  validateMachine();
  std::ostringstream out;
  out.imbue(std::locale::classic());
  out << "name: \"" << name << "\"\n";
  const auto writeArray = [&](const SLM& slm) {
    out << "    array " << slm.id << " { origin: (" << slm.location.first
        << ", " << slm.location.second << ") rows: " << slm.nRows
        << " columns: " << slm.nCols << " spacing: ("
        << slm.siteSeparation.first << ", " << slm.siteSeparation.second
        << ") }\n";
  };
  out << "storage {\n";
  for (const auto& slm : storageZones) {
    writeArray(*slm);
  }
  out << "}\n";
  for (const auto& pair : entanglementZones) {
    out << "array_pair";
    if (const auto id = pair->front().entanglementId_) {
      out << ' ' << *id;
    }
    out << " {\n";
    for (const auto& slm : *pair) {
      writeArray(slm);
    }
    out << "}\n";
  }
  for (const auto& zone : rydbergZones) {
    out << "zone " << zone.name << " {\n    role: cz\n    from: (" << zone.minX
        << ", " << zone.minY << ")\n    to: (" << zone.maxX << ", " << zone.maxY
        << ")\n}\n";
  }
  if (nativeGates) {
    out << "native_gates {\n";
    const auto writeGates = [&](std::string_view mode, const auto& gates) {
      if (!gates.empty()) {
        out << "    " << mode << ": {";
        bool comma = false;
        for (const auto gate : gates) {
          out << (comma ? ", " : "") << qc::toString(gate);
          comma = true;
        }
        out << "}\n";
      }
    };
    writeGates("global", nativeGates->global);
    writeGates("local", nativeGates->local);
    out << "    cz: " << std::boolalpha << nativeGates->cz << "\n}\n";
  }
  for (const auto& aod : aods) {
    out << "aod " << aod->id << " { rows: " << aod->nRows
        << " columns: " << aod->nCols
        << " site_separation: " << aod->siteSeparation << " }\n";
  }
  const auto calibration = [&](const char* key, double rydberg, double single,
                               double transfer) {
    out << key << " {\n    rydberg_gate: " << decimal(rydberg)
        << "\n    single_qubit_gate: " << decimal(single)
        << "\n    atom_transfer: " << decimal(transfer) << "\n}\n";
  };
  if (operationDurations) {
    calibration("operation_duration", operationDurations->timeRydbergGate,
                operationDurations->timeSingleQubitGate,
                operationDurations->timeAtomTransfer);
  }
  if (operationFidelities) {
    calibration("operation_fidelity", operationFidelities->fidelityRydbergGate,
                operationFidelities->fidelitySingleQubitGate,
                operationFidelities->fidelityAtomTransfer);
  }
  if (qubitT1) {
    out << "qubit_spec { T: " << decimal(*qubitT1) << " }\n";
  }
  out << "movement {\n    max_speed: " << playbackDecimal(playback.maxSpeed)
      << "\n}\ntime {\n    load: " << playbackDecimal(playback.load)
      << "\n    store: " << playbackDecimal(playback.store)
      << "\n    ry: " << playbackDecimal(playback.ry)
      << "\n    rz: " << playbackDecimal(playback.rz)
      << "\n    cz: " << playbackDecimal(playback.cz)
      << "\n    unit: \"us\"\n}\ndistance {\n    interaction: "
      << playbackDecimal(playback.interaction) << "\n    unit: \"um\"\n}\n";
  return out.str();
}
} // namespace na::zoned
