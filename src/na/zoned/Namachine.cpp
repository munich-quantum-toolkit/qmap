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
#include <limits>
#include <locale>
#include <nlohmann/json.hpp>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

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

  auto fields(std::initializer_list<std::string_view> allowed) -> Json {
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
        } else {
          value = scalar(token);
        }
      }
    }
    return result;
  }
};

auto readArrays(MachineReader& reader, std::set<std::size_t>& ids) -> Json {
  auto arrays = Json::array();
  for (auto key = reader.next(); key != "}"; key = reader.next()) {
    if (key != "array") {
      throw std::invalid_argument("Expected an array declaration.");
    }
    const auto id = integer(reader.next());
    if (!ids.insert(id).second) {
      throw std::invalid_argument("Duplicate array ID: " + std::to_string(id));
    }
    const auto fields = reader.fields({"origin", "rows", "columns", "spacing"});
    Json array{{"id", id},
               {"location", fields.at("origin")},
               {"r", fields.at("rows")},
               {"c", fields.at("columns")},
               {"site_separation", fields.at("spacing")}};
    const auto slm = SLM::fromJSON(array);
    constexpr auto limit =
        static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max());
    const auto fits = [](std::size_t start, std::size_t count,
                         std::size_t spacing) {
      return start <= limit && spacing <= (limit - start) / count;
    };
    if (!fits(slm.location.first, slm.nCols, slm.siteSeparation.first) ||
        !fits(slm.location.second, slm.nRows, slm.siteSeparation.second) ||
        slm.nRows > limit / slm.nCols) {
      throw std::invalid_argument(
          "Array dimensions exceed the compiler coordinate range.");
    }
    arrays.push_back(std::move(array));
  }
  return arrays;
}

auto positive(const Json& fields, const char* key) -> double {
  const auto& value = fields.at(key);
  if (!value.is_number() || value <= 0) {
    throw std::invalid_argument(std::string(key) +
                                " must be a positive number.");
  }
  return value.get<double>();
}

auto checkPairs(const Architecture& arch) -> void {
  if (arch.nativeGates && !arch.nativeGates->cz) {
    return;
  }
  const auto covered = [&](Position site) {
    for (std::size_t i = 0; i < arch.rydbergRangeMinX.size(); ++i) {
      if (arch.rydbergRangeMinX[i] <= site.first &&
          site.first <= arch.rydbergRangeMaxX[i] &&
          arch.rydbergRangeMinY[i] <= site.second &&
          site.second <= arch.rydbergRangeMaxY[i]) {
        return true;
      }
    }
    return false;
  };
  for (const auto& pair : arch.entanglementZones) {
    const auto& first = pair->front();
    for (std::size_t r = 0; r < first.nRows; ++r) {
      for (std::size_t c = 0; c < first.nCols; ++c) {
        const auto a = arch.exactSLMLocation(first, r, c);
        const auto b = arch.exactSLMLocation(pair->back(), r, c);
        if (!covered(a) || !covered(b)) {
          throw std::invalid_argument(
              "A paired site lies outside the CZ zones.");
        }
        if (std::hypot(
                static_cast<double>(a.first) - static_cast<double>(b.first),
                static_cast<double>(a.second) - static_cast<double>(b.second)) >
            arch.playback.interaction) {
          throw std::invalid_argument(
              "Paired sites exceed the interaction radius.");
        }
      }
    }
  }
}

auto readMachine(MachineReader& reader) -> Architecture {
  Json spec{{"aods", Json::array()},
            {"entanglement_zones", Json::array()},
            {"rydberg_range", Json::array()}};
  std::vector<std::string> zones;
  std::set<std::size_t> arrays, pairs, aods;
  std::set<std::string_view> seen;
  Architecture::Playback playback;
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
      spec["storage_zones"] = {{{"slms", readArrays(reader, arrays)}}};
    } else if (key == "array_pair") {
      const auto token = reader.next();
      Json group = Json::object();
      if (token != "{") {
        const auto id = integer(token);
        if (!pairs.insert(id).second) {
          throw std::invalid_argument("Duplicate array_pair ID: " +
                                      std::to_string(id));
        }
        group["zone_id"] = id;
        reader.expect("{");
      }
      auto slms = readArrays(reader, arrays);
      if (slms.size() != 2 || slms[0]["r"] != slms[1]["r"] ||
          slms[0]["c"] != slms[1]["c"]) {
        throw std::invalid_argument(
            "An array_pair requires two arrays with matching dimensions.");
      }
      group["slms"] = std::move(slms);
      spec["entanglement_zones"].push_back(std::move(group));
    } else if (key == "zone") {
      const auto id = reader.next();
      const auto fields = reader.fields({"role", "from", "to"});
      const bool atomName = id.starts_with("atom") && id.size() > 4 &&
                            id.find_first_not_of("0123456789", 4) == id.npos;
      if (!identifier(id) || atomName || id == Architecture::GlobalZone::name ||
          std::ranges::find(zones, id) != zones.end()) {
        throw std::invalid_argument(
            "Invalid, reserved or duplicate CZ zone name: " + std::string(id));
      }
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
      spec["rydberg_range"].push_back({a, b});
      zones.emplace_back(id);
    } else if (key == "native_gates") {
      spec[key] = reader.fields({"cz", "local", "global"});
    } else if (key == "aod") {
      const auto id = integer(reader.next());
      if (!aods.insert(id).second) {
        throw std::invalid_argument("Duplicate AOD ID: " + std::to_string(id));
      }
      const auto fields = reader.fields({"rows", "columns", "site_separation"});
      spec["aods"].push_back(
          {{"id", id},
           {"r", fields.at("rows")},
           {"c", fields.at("columns")},
           {"site_separation", fields.at("site_separation")}});
    } else if (key == "operation_duration" || key == "operation_fidelity") {
      spec[key] =
          reader.fields({"rydberg_gate", "single_qubit_gate", "atom_transfer"});
    } else if (key == "qubit_spec") {
      spec[key] = reader.fields({"T"});
    } else if (key == "movement") {
      playback.maxSpeed = positive(reader.fields({"max_speed"}), "max_speed");
    } else if (key == "time") {
      const auto fields =
          reader.fields({"load", "store", "ry", "rz", "cz", "unit"});
      if (fields.at("unit") != "us") {
        throw std::invalid_argument("Zoned compilation requires time in us.");
      }
      playback.load = positive(fields, "load");
      playback.store = positive(fields, "store");
      playback.ry = positive(fields, "ry");
      playback.rz = positive(fields, "rz");
      playback.cz = positive(fields, "cz");
    } else if (key == "distance") {
      const auto fields = reader.fields({"interaction", "unit"});
      if (fields.at("unit") != "um") {
        throw std::invalid_argument(
            "Zoned compilation requires distances in um.");
      }
      playback.interaction = positive(fields, "interaction");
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
  auto arch = Architecture::fromJSON(spec);
  arch.rydbergZoneNames = std::move(zones);
  arch.playback = playback;
  checkPairs(arch);
  return arch;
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

auto Architecture::fromNamachineString(std::string_view machine)
    -> Architecture {
  MachineReader reader(machine);
  try {
    return readMachine(reader);
  } catch (const Json::exception& e) {
    throw std::invalid_argument("Invalid machine field: " +
                                std::string(e.what()));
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
  if (name.find('"') != std::string::npos) {
    throw std::invalid_argument("Machine names cannot contain a double quote.");
  }
  if (storageZones.empty() || entanglementZones.empty()) {
    throw std::runtime_error(
        "Cannot export a machine without storage and paired arrays.");
  }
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
  for (std::size_t i = 0; i < rydbergRangeMinX.size(); ++i) {
    out << "zone " << rydbergZoneName(i) << " {\n    role: cz\n    from: ("
        << rydbergRangeMinX.at(i) << ", " << rydbergRangeMinY.at(i)
        << ")\n    to: (" << rydbergRangeMaxX.at(i) << ", "
        << rydbergRangeMaxY.at(i) << ")\n}\n";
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
  out << "movement {\n    max_speed: " << decimal(playback.maxSpeed)
      << "\n}\ntime {\n    load: " << decimal(playback.load)
      << "\n    store: " << decimal(playback.store)
      << "\n    ry: " << decimal(playback.ry)
      << "\n    rz: " << decimal(playback.rz)
      << "\n    cz: " << decimal(playback.cz)
      << "\n    unit: \"us\"\n}\ndistance {\n    interaction: "
      << decimal(playback.interaction) << "\n    unit: \"um\"\n}\n";
  return out.str();
}
} // namespace na::zoned
