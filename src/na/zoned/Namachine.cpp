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
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <nlohmann/json_fwd.hpp>
#include <optional>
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
using Traps = std::map<Position, Position>;
constexpr std::string_view SETTINGS_PREFIX = "// mqt-qmap-v1 ";
constexpr std::string_view PLAYBACK = R"(movement {
    max_speed: 30
}
time {
    load: 1
    store: 1
    ry: 1
    rz: 1
    cz: 1
    unit: "us"
}
distance {
    interaction: 10
    unit: "um"
}
)";

auto arraySettings(const SLM& slm) -> Json {
  Json spec{{"id", slm.id}};
  if (slm.nCols == 1) {
    spec["column_spacing"] = slm.siteSeparation.first;
  }
  if (slm.nRows == 1) {
    spec["row_spacing"] = slm.siteSeparation.second;
  }
  return spec;
}

auto compilerSettings(const Architecture& arch) -> Json {
  Json storage = Json::array();
  for (const auto& slm : arch.storageZones) {
    storage.push_back(arraySettings(*slm));
  }
  Json zones = Json::array();
  for (const auto& pair : arch.entanglementZones) {
    zones.push_back({
        {"zone_id", pair->front().entanglementId_},
        {
            "slms",
            {arraySettings(pair->front()), arraySettings(pair->back())},
        },
    });
  }
  Json spec{
      {"storage_zones", {{{"slms", std::move(storage)}}}},
      {"entanglement_zones", std::move(zones)},
      {"aods", Json::array()},
      {"native_gates", nullptr},
  };
  for (const auto& aod : arch.aods) {
    spec["aods"].push_back({
        {"id", aod->id},
        {"r", aod->nRows},
        {"c", aod->nCols},
        {"site_separation", aod->siteSeparation},
    });
  }
  if (const auto& gates = arch.nativeGates) {
    auto& policy = spec["native_gates"];
    policy = {
        {"cz", gates->cz},
        {"global", Json::array()},
        {"local", Json::array()},
    };
    for (const auto gate : gates->global) {
      policy["global"].push_back(qc::toString(gate));
    }
    for (const auto gate : gates->local) {
      policy["local"].push_back(qc::toString(gate));
    }
  }
  if (const auto& d = arch.operationDurations) {
    spec["operation_duration"] = {
        {"rydberg_gate", d->timeRydbergGate},
        {"single_qubit_gate", d->timeSingleQubitGate},
        {"atom_transfer", d->timeAtomTransfer},
    };
  }
  if (const auto& f = arch.operationFidelities) {
    spec["operation_fidelity"] = {
        {"rydberg_gate", f->fidelityRydbergGate},
        {"single_qubit_gate", f->fidelitySingleQubitGate},
        {"atom_transfer", f->fidelityAtomTransfer},
    };
  }
  if (arch.qubitT1) {
    spec["qubit_spec"] = {{"T", *arch.qubitT1}};
  }
  return spec;
}

// MQT NAViz accepts decimal notation for whole numbers.
auto wholeNumber(std::string_view token) -> std::string_view {
  const auto dot = token.find('.');
  if (dot != std::string_view::npos && dot > 0 &&
      token.find_first_not_of('0', dot + 1) == std::string_view::npos) {
    token = token.substr(0, dot);
  }
  return token;
}

auto integer(std::string_view token) -> std::size_t {
  if (token.empty()) {
    throw std::invalid_argument("Expected a nonnegative integer.");
  }
  std::size_t n = 0;
  const auto* end = std::to_address(token.end());
  const auto [ptr, ec] =
      std::from_chars(std::to_address(token.begin()), end, n);
  if (ec != std::errc{} || ptr != end) {
    throw std::invalid_argument("Expected a nonnegative integer, got '" +
                                std::string(token) + "'.");
  }
  return n;
}

auto readSettings(std::string_view text) -> Json {
  // A repeated key could replace a gate restriction with a more permissive one.
  std::vector<std::set<std::string>> keys;
  return Json::parse(
      text, [&](int, Json::parse_event_t event, const Json& value) {
        if (event == Json::parse_event_t::object_start) {
          keys.emplace_back();
        } else if (event == Json::parse_event_t::object_end) {
          keys.pop_back();
        } else if (event == Json::parse_event_t::key &&
                   !keys.back().insert(value.get<std::string>()).second) {
          throw std::invalid_argument("Duplicate compiler setting: " +
                                      value.get<std::string>());
        }
        return true;
      });
}

/// Read the tokens used by the MQT QMAP machine exporter.
class MachineReader {
  std::string_view input;

public:
  std::optional<Json> settings;
  explicit MachineReader(std::string_view machine) : input(machine) {}

  auto next() -> std::string_view {
    constexpr std::string_view whitespace = " \t\r\n";
    constexpr std::string_view punctuation = "{}():,";
    while (!input.empty()) {
      input.remove_prefix(
          std::min(input.find_first_not_of(whitespace), input.size()));
      if (input.starts_with("//")) {
        const auto line = input.substr(0, input.find('\n'));
        if (line.starts_with(SETTINGS_PREFIX)) {
          if (settings) {
            throw std::invalid_argument(
                "Duplicate MQT QMAP compiler settings.");
          }
          settings = readSettings(line.substr(SETTINGS_PREFIX.size()));
        } else if (line.starts_with("// mqt-qmap-")) {
          throw std::invalid_argument(
              "Unsupported MQT QMAP compiler settings version.");
        }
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

  auto position() -> Position {
    expect("(");
    const auto x = integer(wholeNumber(next()));
    expect(",");
    const auto y = integer(wholeNumber(next()));
    expect(")");
    return {x, y};
  }
};

using Fields = std::map<std::string_view, std::string_view>;
auto readFields(MachineReader& reader) -> Fields {
  Fields fields;
  reader.expect("{");
  for (auto key = reader.next(); key != "}"; key = reader.next()) {
    reader.expect(":");
    if (!fields.emplace(key, wholeNumber(reader.next())).second) {
      throw std::invalid_argument("Duplicate machine property: " +
                                  std::string(key));
    }
  }
  return fields;
}

struct Machine {
  std::map<std::size_t, Traps> arrays;
  std::map<std::string_view, std::pair<Position, Position>> zones;
  std::map<std::string_view, Fields> playbackFields;
  std::optional<std::string_view> name;

  auto readTrap(MachineReader& reader) -> void {
    const auto nameToken = reader.next();
    const auto first = nameToken.find('_');
    const auto last = nameToken.rfind('_');
    if (!nameToken.starts_with("trap") || first == std::string_view::npos ||
        first == last) {
      throw std::invalid_argument("Expected trap<ID>_<row>_<column>, got '" +
                                  std::string(nameToken) + "'.");
    }
    const auto id = integer(nameToken.substr(4, first - 4));
    const auto row = integer(nameToken.substr(first + 1, last - first - 1));
    const auto col = integer(nameToken.substr(last + 1));
    reader.expect("{");
    reader.expect("position");
    reader.expect(":");
    if (!arrays[id].emplace(Position{row, col}, reader.position()).second) {
      throw std::invalid_argument("Duplicate trap: " + std::string(nameToken));
    }
    reader.expect("}");
  }

  auto readZone(MachineReader& reader) -> void {
    const auto id = reader.next();
    reader.expect("{");
    const auto key = reader.next();
    if (key != "from" && key != "to") {
      throw std::invalid_argument("Expected zone bounds for " +
                                  std::string(id));
    }
    reader.expect(":");
    auto from = reader.position();
    reader.expect(key == "from" ? "to" : "from");
    reader.expect(":");
    auto to = reader.position();
    reader.expect("}");
    if (key == "to") {
      std::swap(from, to);
    }
    if (from.first > to.first || from.second > to.second ||
        !zones.emplace(id, std::pair{from, to}).second) {
      throw std::invalid_argument("Duplicate zone or reversed bounds: " +
                                  std::string(id));
    }
  }

  explicit Machine(MachineReader& reader) {
    for (auto key = reader.next(); !key.empty(); key = reader.next()) {
      if (key == "name") {
        reader.expect(":");
        const auto s = reader.next();
        if (name || !s.starts_with('"') || !s.ends_with('"')) {
          throw std::invalid_argument("Expected one quoted machine name.");
        }
        name = s.substr(1, s.size() - 2);
      } else if (key == "trap") {
        readTrap(reader);
      } else if (key == "zone") {
        readZone(reader);
      } else if (key == "movement" || key == "time" || key == "distance") {
        if (!playbackFields.emplace(key, readFields(reader)).second) {
          throw std::invalid_argument("Duplicate playback block: " +
                                      std::string(key));
        }
      } else {
        throw std::invalid_argument("Unsupported machine field: " +
                                    std::string(key));
      }
    }
  }
};

auto readArray(Json& spec, std::map<std::size_t, Traps>& arrays) -> void {
  if (!spec.at("id").is_number_unsigned()) {
    throw std::invalid_argument("SLM ID must be a nonnegative integer.");
  }
  const auto id = spec.at("id").get<std::size_t>();
  const auto node = arrays.extract(id);
  const auto label = "SLM " + std::to_string(id);
  if (!node || !node.mapped().contains({0, 0})) {
    throw std::invalid_argument(label +
                                " requires a unique trap at row 0, column 0.");
  }
  const auto& traps = node.mapped();
  const auto origin = traps.begin()->second;
  const auto cols = static_cast<std::size_t>(
      std::distance(traps.begin(), traps.lower_bound({1, 0})));
  const auto rows = traps.size() / cols;
  const auto spacing = [&](const char* key, std::size_t count, Position next,
                           std::size_t start, bool horizontal) -> std::size_t {
    if (count == 1) {
      if (!spec.contains(key) || !spec.at(key).is_number_unsigned() ||
          spec.at(key) == 0) {
        throw std::invalid_argument(label + " requires a positive " + key +
                                    " on its singleton axis.");
      }
      return spec.at(key).get<std::size_t>();
    }
    if (!traps.contains(next) || spec.contains(key)) {
      throw std::invalid_argument(label +
                                  " requires a complete rectangular grid.");
    }
    const auto position = traps.at(next);
    const auto end = horizontal ? position.first : position.second;
    if (end <= start) {
      throw std::invalid_argument(label +
                                  " requires increasing trap coordinates.");
    }
    return end - start;
  };
  const auto dx = spacing("column_spacing", cols, {0, 1}, origin.first, true);
  const auto dy = spacing("row_spacing", rows, {1, 0}, origin.second, false);
  constexpr auto limit =
      static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max());
  if (origin.first > limit || origin.second > limit ||
      dx > (limit - origin.first) / cols ||
      dy > (limit - origin.second) / rows) {
    throw std::invalid_argument(label +
                                " exceeds the compiler coordinate range.");
  }
  std::size_t i = 0;
  for (const auto& [index, pos] : traps) {
    const auto [r, c] = index;
    if (r != i / cols || c != i % cols || r >= rows ||
        pos != Position{origin.first + c * dx, origin.second + r * dy}) {
      throw std::invalid_argument(
          label +
          " requires a complete rectangular grid with uniform spacing.");
    }
    ++i;
  }
  spec = {
      {"id", id},
      {"r", rows},
      {"c", cols},
      {"location", origin},
      {"site_separation", {dx, dy}},
  };
}

} // namespace
auto Architecture::fromNamachineFile(const std::string& filename)
    -> Architecture {
  const std::ifstream input(filename);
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
  try {
    MachineReader reader(machine);
    Machine parsed(reader);
    if (!reader.settings || !reader.settings->contains("native_gates")) {
      throw std::invalid_argument(
          "Missing MQT QMAP compiler settings or native gate policy. "
          "Re-export the original zoned architecture.");
    }
    if (!parsed.name) {
      throw std::invalid_argument("Missing machine name.");
    }
    MachineReader defaultsReader(PLAYBACK);
    const Machine defaults(defaultsReader);
    for (const auto& [block, fields] : defaults.playbackFields) {
      if (parsed.playbackFields[block] != fields) {
        throw std::invalid_argument(
            "Unsupported " + std::string(block) +
            " settings. Expected MQT QMAP playback values.");
      }
    }
    auto& spec = *reader.settings;
    spec["name"] = *parsed.name;
    if (spec.at("native_gates").is_null()) {
      spec.erase("native_gates");
    }
    for (const auto* key : {"storage_zones", "entanglement_zones"}) {
      for (auto& zone : spec.at(key)) {
        auto& slms = zone.at("slms");
        for (auto& slm : slms) {
          readArray(slm, parsed.arrays);
        }
        if (slms.size() == 2 && std::string_view(key) == "entanglement_zones" &&
            (slms[0]["r"] != slms[1]["r"] || slms[0]["c"] != slms[1]["c"])) {
          throw std::invalid_argument(
              "Paired entanglement arrays must have matching dimensions.");
        }
      }
    }
    if (!parsed.arrays.empty()) {
      throw std::invalid_argument("Traps reference undeclared SLM " +
                                  std::to_string(parsed.arrays.begin()->first) +
                                  ".");
    }
    const auto global = parsed.zones.extract(GlobalZone::name);
    if (!global) {
      throw std::invalid_argument("Missing global rotation zone.");
    }
    auto& ranges = spec["rydberg_range"] = Json::array();
    while (!parsed.zones.empty()) {
      const auto name = getRydbergZoneName(ranges.size());
      const auto zone = parsed.zones.extract(name);
      if (!zone) {
        throw std::invalid_argument("Expected CZ zone '" + name + "', found '" +
                                    std::string(parsed.zones.begin()->first) +
                                    "'.");
      }
      ranges.push_back(zone.mapped());
    }
    auto arch = fromJSON(spec);
    const auto [x1, y1, x2, y2] = arch.getGlobalZone();
    if (global.mapped() != std::pair{Position{x1, y1}, Position{x2, y2}}) {
      throw std::invalid_argument(
          "The global rotation zone must match the bounds of all arrays.");
    }
    return arch;
  } catch (const Json::exception& e) {
    throw std::invalid_argument("Invalid MQT QMAP compiler settings: " +
                                std::string(e.what()));
  }
}

auto Architecture::exportNAVizMachine() const -> std::string {
  if (name.find('"') != std::string::npos) {
    throw std::invalid_argument(
        "MQT NAViz machine names cannot contain a double quote.");
  }
  std::stringstream ss;
  ss << "name: \"" << name << "\"\n";
  ss << PLAYBACK;
  ss << SETTINGS_PREFIX << compilerSettings(*this).dump() << '\n';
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
  const auto writeTraps = [&](const SLM& slm) {
    for (std::size_t row = 0; row < slm.nRows; ++row) {
      for (std::size_t col = 0; col < slm.nCols; ++col) {
        const auto [x, y] = exactSLMLocation(slm, row, col);
        ss << "trap trap" << slm.id << "_" << row << "_" << col << " {\n";
        ss << "    position: (" << x << ", " << y << ")\n}\n";
      }
    }
  };
  for (const auto& slm : storageZones) {
    writeTraps(*slm);
  }
  for (const auto& zone : entanglementZones) {
    for (const auto& slm : *zone) {
      writeTraps(slm);
    }
  }
  return ss.str();
}
} // namespace na::zoned
