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

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <gmock/gmock-matchers.h>
#include <gtest/gtest.h>
#include <limits>
#include <nlohmann/json.hpp>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>

namespace na::zoned {
constexpr std::string_view architectureJson = R"({
  "name": "full_compute_store_architecture",
  "operation_duration": {"rydberg_gate": 0.36, "single_qubit_gate": 52, "atom_transfer": 15},
  "operation_fidelity": {
    "rydberg_gate": 0.995,
    "single_qubit_gate": 0.9997,
    "atom_transfer": 0.999
  },
  "qubit_spec": {"T": 1.5e6},
  "storage_zones": [{
    "slms": [{
      "id": 0,
      "site_separation": [3, 3],
      "r": 20,
      "c": 20,
      "location": [0, 0]}],
    "offset": [0, 0],
    "dimension": [60, 60]
  }],
  "entanglement_zones": [{
    "zone_id": 0,
    "slms": [
      {
        "id": 1,
        "site_separation": [12, 10],
        "r": 4,
        "c": 4,
        "location": [5, 70]
      },
      {
        "id": 2,
        "site_separation": [12, 10],
        "r": 4,
        "c": 4,
        "location": [7, 70]
      }],
    "offset": [5, 70],
    "dimension": [50, 40]
  }],
  "aods":[{"id": 0, "site_separation": 2, "r": 20, "c": 20}],
  "rydberg_range": [[[0, 58], [65, 105]]]
})";
class TwoZoneArchitectureTest : public ::testing::Test {
protected:
  Architecture arch;
  TwoZoneArchitectureTest()
      : arch(Architecture::fromJSONString(architectureJson)) {}
};
TEST_F(TwoZoneArchitectureTest, Load) {}
TEST_F(TwoZoneArchitectureTest, Storage) {
  EXPECT_EQ(arch.storageZones.size(), 1);
  EXPECT_EQ(arch.storageZones.front()->nRows, 20);
  EXPECT_EQ(arch.storageZones.front()->nCols, 20);
}
TEST_F(TwoZoneArchitectureTest, Distance) {
  const auto& slm1 = *arch.storageZones.front();
  EXPECT_EQ(arch.distance(slm1, 0, 0, slm1, 0, 1), slm1.siteSeparation.first);
  EXPECT_EQ(arch.distance(slm1, 0, 0, slm1, 1, 0), slm1.siteSeparation.second);

  const auto& slm2 = arch.entanglementZones.front()->front();
  EXPECT_EQ(arch.distance(slm1, 0, 0, slm2, 0, 0),
            std::hypot(static_cast<double>(slm1.location.first) -
                           static_cast<double>(slm2.location.first),
                       static_cast<double>(slm1.location.second) -
                           static_cast<double>(slm2.location.second)));
}
TEST_F(TwoZoneArchitectureTest, NearestStorageSite) {
  const auto& entanglementSLM = arch.entanglementZones.front()->front();
  const auto& [nearestSLM, nearestRow, nearestCol] =
      arch.nearestStorageSite(entanglementSLM, 0, 0);
  const auto minDistance =
      arch.distance(entanglementSLM, 0, 0, nearestSLM, nearestRow, nearestCol);
  for (const auto& slm : arch.storageZones) {
    for (std::size_t r = 0; r < slm->nRows; ++r) {
      for (std::size_t c = 0; c < slm->nCols; ++c) {
        const auto distance = arch.distance(entanglementSLM, 0, 0, *slm, r, c);
        EXPECT_GE(distance, minDistance);
      }
    }
  }
}
TEST_F(TwoZoneArchitectureTest, NearestEntanglementSite) {
  const auto& storageSLM = *arch.storageZones.front();
  const auto& [nearestSLM, nearestRow, nearestCol] =
      arch.nearestEntanglementSite(storageSLM, 0, 0, storageSLM, 0, 1);
  const auto minDistance =
      arch.distance(storageSLM, 0, 0, nearestSLM, nearestRow, nearestCol) +
      arch.distance(storageSLM, 0, 1, nearestSLM, nearestRow, nearestCol);
  for (const auto& slms : arch.entanglementZones) {
    for (const auto& slm : *slms) {
      for (std::size_t r = 0; r < slm.nRows; ++r) {
        for (std::size_t c = 0; c < slm.nCols; ++c) {
          const auto distance = arch.distance(storageSLM, 0, 0, slm, r, c) +
                                arch.distance(storageSLM, 0, 1, slm, r, c);
          EXPECT_GE(distance, minDistance);
        }
      }
    }
  }
}
TEST(ArchitectureTest, NearestSitesAcrossArrays) {
  auto spec = nlohmann::json::parse(architectureJson);
  spec["rydberg_range"][0][0][1] = 65;
  auto& storage = spec["storage_zones"][0]["slms"];
  storage[0].update({{"r", 1},
                     {"c", 2},
                     {"site_separation", {10, 3}},
                     {"location", {0, 60}}});
  storage.push_back(
      R"({"id": 3, "r": 1, "c": 1, "site_separation": [3, 3], "location": [5, 59]})"_json);
  const auto arch = Architecture::fromJSON(spec);
  const auto& a = *arch.storageZones[0];
  const auto& b = *arch.storageZones[1];
  // The first array is closer to (5, 70), but the second has the closer trap.
  const auto& gate = arch.entanglementZones[0]->front();
  EXPECT_EQ(arch.nearestStorageSite(gate, 0, 0), (Site{b, 0, 0}));
  EXPECT_EQ(arch.nearestEntanglementSite(a, 0, 1, b, 0, 0),
            arch.nearestEntanglementSite(b, 0, 0, a, 0, 1));
}
TEST_F(TwoZoneArchitectureTest, FailedExportPreservesMachineFile) {
  const auto path = arch.name + ".namachine";
  const auto original = arch.toNamachineString();
  ASSERT_NO_THROW(arch.toNamachineFile(path));
  const auto id = arch.storageZones.front()->id;
  arch.storageZones.front()->id = arch.entanglementZones.front()->front().id;
  EXPECT_THROW(arch.toNamachineFile(path), std::invalid_argument);
  arch.storageZones.front()->id = id;
  arch.playback.interaction = 1;
  EXPECT_THROW(arch.toNamachineFile(path), std::invalid_argument);
  arch.playback.interaction = 10;
  arch.playback.maxSpeed = 1e-20;
  EXPECT_THROW(arch.toNamachineFile(path), std::invalid_argument);
  arch.playback.maxSpeed = 30;
  arch.operationDurations->timeRydbergGate =
      std::numeric_limits<double>::infinity();
  EXPECT_THROW(arch.toNamachineFile(path), std::invalid_argument);
  std::ostringstream contents;
  contents << std::ifstream(path).rdbuf();
  EXPECT_EQ(contents.str(), original);
  std::filesystem::remove(path);
}
TEST_F(TwoZoneArchitectureTest, MachineFileErrors) {
  const auto path =
      (std::filesystem::path(TEST_FOUR_ATOMS_MACHINE) / "missing").string();
  EXPECT_THAT([&] { return Architecture::fromNamachineFile(path); },
              ::testing::ThrowsMessage<std::invalid_argument>(
                  ::testing::HasSubstr(path)));
  EXPECT_THAT(
      [&] { arch.toNamachineFile(path); },
      ::testing::ThrowsMessage<std::runtime_error>(::testing::HasSubstr(path)));
}
TEST(ArchitectureTest, ExportEmptyArchitecture) {
  EXPECT_THROW(std::ignore = Architecture{}.toNamachineString(),
               std::runtime_error);
}
TEST(ArchitectureTest, ExportMultipleRangesForOneEntanglementZone) {
  auto spec = nlohmann::json::parse(architectureJson);
  spec["rydberg_range"] = {{{0, 58}, {65, 85}}, {{0, 86}, {65, 105}}};
  const auto machine = Architecture::fromJSON(spec).toNamachineString();
  EXPECT_THAT(machine,
              ::testing::HasSubstr("zone zone_cz1 {\n    role: cz\n    from: "
                                   "(0, 86)\n    to: (65, 105)\n}"));
}
TEST_F(TwoZoneArchitectureTest, ImportCompilerSettings) {
  arch.operationDurations->timeRydbergGate = 1e-8;
  const auto imported =
      Architecture::fromNamachineString(arch.toNamachineString());
  ASSERT_TRUE(imported.operationDurations);
  EXPECT_EQ(imported.operationDurations->timeRydbergGate, 1e-8);
  EXPECT_EQ(imported.operationDurations->timeSingleQubitGate, 52);
  EXPECT_EQ(imported.operationDurations->timeAtomTransfer, 15);
  ASSERT_TRUE(imported.operationFidelities);
  EXPECT_EQ(imported.operationFidelities->fidelityRydbergGate, 0.995);
  EXPECT_EQ(imported.qubitT1, 1.5e6);
  ASSERT_EQ(imported.aods.size(), 1);
  EXPECT_EQ(imported.aods.front()->nRows, 20);
  EXPECT_FALSE(imported.nativeGates);
}

TEST(ArchitectureTest, ImportOrderedArraysAndZoneIds) {
  auto original = Architecture::fromJSONFile(TEST_TWO_STORAGE_ARRAYS);
  original.playback.maxSpeed = 17.5;
  std::swap(original.storageZones[0], original.storageZones[1]);
  const auto machine = original.toNamachineString();
  EXPECT_THAT(machine,
              ::testing::HasSubstr("zone zone_cz0 {\n    role: cz\n    from: "
                                   "(1, 24)\n    to: (21, 28)\n}"));
  const auto imported = Architecture::fromNamachineString(machine);
  EXPECT_EQ(imported.playback.maxSpeed, 17.5);
  ASSERT_EQ(imported.storageZones.size(), 2);
  EXPECT_EQ(imported.storageZones[0]->id, original.storageZones[0]->id);
  EXPECT_EQ(imported.storageZones[1]->id, original.storageZones[1]->id);
  ASSERT_EQ(imported.entanglementZones.size(), 1);
  EXPECT_EQ(imported.entanglementZones.front()->front().entanglementId_, 7);
  EXPECT_EQ(imported.rydbergZones, original.rydbergZones);
  EXPECT_FALSE(imported.operationDurations);
  EXPECT_FALSE(imported.operationFidelities);
  EXPECT_FALSE(imported.qubitT1);
}

TEST(ArchitectureTest, RejectUnsupportedNamachine) {
  std::ostringstream machine;
  machine << std::ifstream(TEST_FOUR_ATOMS_MACHINE).rdbuf();
  ASSERT_TRUE(machine);
  const auto rejects = [&](std::string_view from, std::string_view to,
                           const char* message) {
    auto edited = machine.str();
    const auto pos = edited.find(from);
    ASSERT_NE(pos, std::string::npos) << from;
    edited.replace(pos, from.size(), to);
    EXPECT_THAT([&] { return Architecture::fromNamachineString(edited); },
                ::testing::ThrowsMessage<std::invalid_argument>(
                    ::testing::HasSubstr(message)));
  };
  rejects("storage {", "trap legacy {", "Individual traps");
  rejects("cz: true", "cz: false cz: true", "Duplicate machine property: cz");
  rejects("array 2", "array 1", "Duplicate array ID");
  rejects("columns: 1", "columns: 2", "matching row and column counts");
  rejects("from: (6, 36)", "", "'from'");
  rejects("to: (18, 44)", "to: (12, 44)", "share a CZ zone");
  rejects("zone interaction_area", "zone atom0",
          "reserved or duplicate CZ zone name");
  rejects("role: cz", "role: storage", "requires CZ zones");
  rejects("origin: (16, 8)", "origin: (16.5, 8)", "nonnegative integer");
  rejects("origin: (14, 40)", "origin: (8, 40)", "share site");
  rejects("from: (6, 36)", "from: (6, 8)", "Storage traps");
  rejects("to: (18, 44)",
          "to: (10, 44) } zone other { role: cz from: (12, 36) to: (18, 44)",
          "share a CZ zone");
  rejects("max_speed: 30", "max_speed: 0.00012345678901234567",
          "playback range");
  rejects("max_speed: 30", "max_speed: 18446744073709551615",
          "Rounding 'max_speed' exceeds the MQT NAViz playback range");
  rejects("cz: true", "local: {z,}", "after the comma");
  rejects("unit: \"us\"", "unit: \"ns\"", "time in us");
  rejects("unit: \"um\"", "unit: \"nm\"", "distances in um");
  rejects("cz: true", "cnot: true", "Unsupported machine property: cnot");
  rejects("interaction: 10.0", "interaction: 5.0", "interaction radius");
}

TEST(ArchitectureTest, ExportInteractionRadius) {
  auto spec = nlohmann::json::parse(architectureJson);
  auto& pair = spec["entanglement_zones"][0]["slms"];
  // The maximum x and y offsets occur at different ends of their axes.
  pair[1]["location"] = {7, 78};
  pair[1]["site_separation"] = {14, 8};
  auto arch = Architecture::fromJSON(spec);
  EXPECT_THROW((void)arch.toNamachineString(), std::invalid_argument);
  arch.playback.interaction = 12;
  EXPECT_NO_THROW(
      (void)Architecture::fromNamachineString(arch.toNamachineString()));
  spec["native_gates"] = {{"cz", false}};
  EXPECT_NO_THROW((void)Architecture::fromJSON(spec).toNamachineString());
}

TEST(ArchitectureTest, InvalidName) {
  nlohmann::json spec = R"({
  "name": 42
})"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, MissingName) {
  nlohmann::json spec = R"({
})"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, InvalidNativeGates) {
  for (const auto& spec :
       {R"([])"_json, R"({"global":false})"_json, R"({"local":[1]})"_json,
        R"({"local":["cx"]})"_json, R"({"global":["i"]})"_json,
        R"({"cz":1})"_json, R"({"globals":[]})"_json}) {
    SCOPED_TRACE(spec.dump());
    EXPECT_THROW(std::ignore = NativeGates::fromJSON(spec),
                 std::invalid_argument);
  }
}
TEST(ArchitectureTest, InvalidDurations) {
  nlohmann::json spec = R"({
  "name": "invalid_architecture",
  "operation_duration": 0
})"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, InvalidRydbergDuration) {
  nlohmann::json spec = R"({
  "name": "invalid_architecture",
  "operation_duration": {"rydberg_gate": "0.36µs", "single_qubit_gate": 52, "atom_transfer": 15}
})"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, MissingRydbergDuration) {
  nlohmann::json spec = R"({
  "name": "invalid_architecture",
  "operation_duration": {"single_qubit_gate": 52, "atom_transfer": 15}
})"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, InvalidTransferDuration) {
  nlohmann::json spec = R"({
  "name": "invalid_architecture",
  "operation_duration": {"rydberg_gate": 0.36, "single_qubit_gate": 52, "atom_transfer": "15 us"}
})"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, MissingTransferDuration) {
  nlohmann::json spec = R"({
  "name": "invalid_architecture",
  "operation_duration": {"rydberg_gate": 0.36, "single_qubit_gate": 52}
})"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, InvalidSingleQubitOperationDuration) {
  nlohmann::json spec = R"({
  "name": "invalid_architecture",
  "operation_duration": {"rydberg_gate": 0.36, "single_qubit_gate": "52us", "atom_transfer": 15}
})"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, MissingSingleQubitOperationDuration) {
  nlohmann::json spec = R"({
  "name": "invalid_architecture",
  "operation_duration": {"rydberg_gate": 0.36, "atom_transfer": 15}
})"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, InvalidFidelities) {
  nlohmann::json spec = R"({
  "name": "invalid_architecture",
  "operation_duration": 0
})"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, InvalidRydbergFidelity) {
  nlohmann::json spec = R"({
  "name": "invalid_architecture",
  "operation_fidelity": {
    "rydberg_gate": "0.995",
    "single_qubit_gate": 0.9997,
    "atom_transfer": 0.999
  }
})"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, MissingRydbergFidelity) {
  nlohmann::json spec = R"({
  "name": "invalid_architecture",
  "operation_fidelity": {
    "single_qubit_gate": 0.9997,
    "atom_transfer": 0.999
  }
})"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, InvalidTransferFidelity) {
  nlohmann::json spec = R"({
  "name": "invalid_architecture",
  "operation_fidelity": {
    "rydberg_gate": 0.995,
    "single_qubit_gate": 0.9997,
    "atom_transfer": "0.999"
  }
})"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, MissingTransferFidelity) {
  nlohmann::json spec = R"({
  "name": "invalid_architecture",
  "operation_fidelity": {
    "rydberg_gate": 0.995,
    "single_qubit_gate": 0.9997
  }
})"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, InvalidSingleQubitOperationFidelity) {
  nlohmann::json spec = R"({
  "name": "invalid_architecture",
  "operation_fidelity": {
    "rydberg_gate": 0.995,
    "single_qubit_gate": "0.9997",
    "atom_transfer": 0.999
  }
})"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, MissingSingleQubitOperationFidelity) {
  nlohmann::json spec = R"({
  "name": "invalid_architecture",
  "operation_fidelity": {
    "rydberg_gate": 0.995,
    "atom_transfer": 0.999
  }
})"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, InvalidQubitSpec) {
  nlohmann::json spec = R"({
  "name": "invalid_architecture",
  "qubit_spec": 1.5e6
})"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, InvalidT1) {
  nlohmann::json spec = R"({
  "name": "invalid_architecture",
  "qubit_spec": {"T": "1.5e6"}
})"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, MissingT1) {
  nlohmann::json spec = R"({
  "name": "invalid_architecture",
  "qubit_spec": {}
})"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, InvalidRydbergRange1) {
  nlohmann::json spec = R"({
  "name": "invalid_architecture",
  "rydberg_range": []
})"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, InvalidRydbergRange2) {
  nlohmann::json spec = R"({
  "name": "invalid_architecture",
  "rydberg_range": [[[2, 1]]]
})"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, MissingRydbergRange) {
  nlohmann::json spec = R"({
  "name": "invalid_architecture"
})"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, InvalidStorage) {
  auto spec = nlohmann::json::parse(architectureJson);
  auto& slms = spec["storage_zones"][0]["slms"];
  for (const auto count : {-1, 0}) {
    slms[0]["r"] = count;
    EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
                 std::invalid_argument);
  }
  slms[0]["r"] = 2;
  slms[0]["site_separation"][0] = 0;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
  slms[0]["site_separation"][0] = 3;
  slms[0]["c"] = std::numeric_limits<size_t>::max();
  EXPECT_THROW((void)Architecture::fromJSON(spec), std::invalid_argument);
  slms.clear();
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
  spec["storage_zones"] = R"([{}])"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
  spec["storage_zones"] = nlohmann::json::array();
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
  spec["storage_zones"] = nlohmann::json::object();
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
  spec.erase("storage_zones");
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, SharedStorageCoordinates) {
  auto spec = nlohmann::json::parse(architectureJson);
  auto& slms = spec["storage_zones"][0]["slms"];
  slms.push_back(
      R"({"id": 3, "r": 2, "c": 2, "site_separation": [4, 2], "location": [53, 55]})"_json);
  // Only the last site of each array coincides.
  EXPECT_THAT([&] { (void)Architecture::fromJSON(spec); },
              ::testing::ThrowsMessage<std::invalid_argument>(
                  ::testing::HasSubstr("share site (57, 57)")));
  // The arrays may share columns if their sites have distinct y-coordinates.
  slms[1]["location"][1] = 53;
  EXPECT_NO_THROW(std::ignore = Architecture::fromJSON(spec));
}
TEST(ArchitectureTest, PairedTraps) {
  auto spec = nlohmann::json::parse(architectureJson);
  auto& pair = spec["entanglement_zones"][0]["slms"];
  for (const auto* dimension : {"r", "c"}) {
    pair[1][dimension] = 3;
    EXPECT_THROW((void)Architecture::fromJSON(spec), std::invalid_argument);
    pair[1][dimension] = 4;
  }
  pair[1]["location"] = pair[0]["location"];
  EXPECT_THROW((void)Architecture::fromJSON(spec), std::invalid_argument);

  // Disabling CZ removes the coverage requirement, but traps must stay
  // distinct.
  spec["native_gates"] = {{"cz", false}};
  pair[1]["location"] = {0, 0};
  EXPECT_THROW((void)Architecture::fromJSON(spec), std::invalid_argument);
}

TEST(ArchitectureTest, CZZoneCoverage) {
  auto spec = nlohmann::json::parse(architectureJson);
  auto& ranges = spec["rydberg_range"];
  ranges.push_back({{1, 1}, {2, 2}}); // Between storage traps.
  EXPECT_NO_THROW((void)Architecture::fromJSON(spec));
  ranges[0][0][1] = 57; // The last storage row lies on the boundary.
  EXPECT_THROW((void)Architecture::fromJSON(spec), std::invalid_argument);
  ranges = {{{0, 58}, {5, 105}}};
  EXPECT_THROW((void)Architecture::fromJSON(spec), std::invalid_argument);
  // Covering each trap separately cannot execute the first pair's CZ.
  ranges.push_back({{6, 58}, {65, 105}});
  EXPECT_THROW((void)Architecture::fromJSON(spec), std::invalid_argument);
  spec["native_gates"] = {{"cz", false}};
  EXPECT_NO_THROW((void)Architecture::fromJSON(spec));
}

TEST(ArchitectureTest, InvalidSLMId) {
  auto spec = nlohmann::json::parse(architectureJson);
  auto& slm = spec["storage_zones"][0]["slms"][0];
  for (const auto& id : R"(["one", -1, 7.5])"_json) {
    slm["id"] = id;
    EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
                 std::invalid_argument);
  }
  slm.erase("id");
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, InvalidSLMSeparation) {
  nlohmann::json spec = R"({
  "name": "invalid_architecture",
  "storage_zones": [{
    "slms": [{
      "id": 0,
      "site_separation": 3,
      "r": 20,
      "c": 20,
      "location": [0, 0]}],
    "offset": [0, 0],
    "dimension": [60, 60]
  }],
  "rydberg_range": [[[0, 0], [2, 1]]]
})"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, MissingSLMSeparation) {
  nlohmann::json spec = R"({
  "name": "invalid_architecture",
  "storage_zones": [{
    "slms": [{
      "id": 0,
      "r": 20,
      "c": 20,
      "location": [0, 0]}],
    "offset": [0, 0],
    "dimension": [60, 60]
  }],
  "rydberg_range": [[[0, 0], [2, 1]]]
})"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, InvalidSLMLocation) {
  auto slm =
      nlohmann::json::parse(architectureJson)["storage_zones"][0]["slms"][0];
  for (const auto& value : R"([-1, 1.5])"_json) {
    slm["location"][0] = value;
    EXPECT_THROW((void)SLM::fromJSON(slm), std::invalid_argument);
  }
  nlohmann::json spec = R"({
  "name": "invalid_architecture",
  "storage_zones": [{
    "slms": [{
      "id": 0,
      "site_separation": [3, 3],
      "r": 20,
      "c": 20,
      "location": 0}],
    "offset": [0, 0],
    "dimension": [60, 60]
  }],
  "rydberg_range": [[[0, 0], [2, 1]]]
})"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, MissingSLMLocation) {
  nlohmann::json spec = R"({
  "name": "invalid_architecture",
  "storage_zones": [{
    "slms": [{
      "id": 0,
      "site_separation": [3, 3],
      "r": 20,
      "c": 20}],
    "offset": [0, 0],
    "dimension": [60, 60]
  }],
  "rydberg_range": [[[0, 0], [2, 1]]]
})"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, InvalidSLMRows) {
  nlohmann::json spec = R"({
  "name": "invalid_architecture",
  "storage_zones": [{
    "slms": [{
      "id": 0,
      "site_separation": [3, 3],
      "r": "twenty",
      "c": 20,
      "location": [0, 0]}],
    "offset": [0, 0],
    "dimension": [60, 60]
  }],
  "rydberg_range": [[[0, 0], [2, 1]]]
})"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, MissingSLMRows) {
  nlohmann::json spec = R"({
  "name": "invalid_architecture",
  "storage_zones": [{
    "slms": [{
      "id": 0,
      "site_separation": [3, 3],
      "c": 20,
      "location": [0, 0]}],
    "offset": [0, 0],
    "dimension": [60, 60]
  }],
  "rydberg_range": [[[0, 0], [2, 1]]]
})"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, InvalidSLMColumns) {
  nlohmann::json spec = R"({
  "name": "invalid_architecture",
  "storage_zones": [{
    "slms": [{
      "id": 0,
      "site_separation": [3, 3],
      "r": 20,
      "c": "twenty",
      "location": [0, 0]}],
    "offset": [0, 0],
    "dimension": [60, 60]
  }],
  "rydberg_range": [[[0, 0], [2, 1]]]
})"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, MissingSLMColumns) {
  nlohmann::json spec = R"({
  "name": "invalid_architecture",
  "storage_zones": [{
    "slms": [{
      "id": 0,
      "site_separation": [3, 3],
      "r": 20,
      "location": [0, 0]}],
    "offset": [0, 0],
    "dimension": [60, 60]
  }],
  "rydberg_range": [[[0, 0], [2, 1]]]
})"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, SLMEqualityOperator) {
  const auto slm = SLM::fromJSON(R"({
  "id": 0,
  "site_separation": [3, 3],
  "r": 20,
  "c": 20,
  "location": [0, 0]
})"_json);
  // &other == this
  EXPECT_TRUE(slm == slm);
  const auto slmOther = SLM::fromJSON(R"({
  "id": 0,
  "site_separation": [3, 3],
  "r": 20,
  "c": 20,
  "location": [0, 0]
})"_json);
  // equal slm
  EXPECT_TRUE(slm == slmOther);
  const auto slmOtherLocation = SLM::fromJSON(R"({
  "id": 0,
  "site_separation": [3, 3],
  "r": 20,
  "c": 20,
  "location": [1, 0]
})"_json);
  // other.location != location
  EXPECT_FALSE(slm == slmOtherLocation);
  const auto slmOtherRows = SLM::fromJSON(R"({
  "id": 0,
  "site_separation": [3, 3],
  "r": 21,
  "c": 20,
  "location": [0, 0]
})"_json);
  // other.nRows != nRows || other.nCols != nCols
  EXPECT_FALSE(slm == slmOtherRows);
  const auto slmOtherSeparation = SLM::fromJSON(R"({
  "id": 0,
  "site_separation": [4, 3],
  "r": 20,
  "c": 20,
  "location": [0, 0]
})"_json);
  // other.siteSeparation != siteSeparation
  EXPECT_FALSE(slm == slmOtherSeparation);
  auto slmEntanglement = SLM::fromJSON(R"({
  "id": 0,
  "site_separation": [4, 3],
  "r": 20,
  "c": 20,
  "location": [0, 0]
})"_json);
  slmEntanglement.entanglementId_ = 0;
  // other.entanglementZone_ != entanglementZone_
  EXPECT_FALSE(slm == slmEntanglement);
  auto slmOtherEntanglement = SLM::fromJSON(R"({
  "id": 0,
  "site_separation": [4, 3],
  "r": 20,
  "c": 20,
  "location": [0, 0]
})"_json);
  slmEntanglement.entanglementId_ = 1;
  // other.entanglementZone_ != entanglementZone_
  EXPECT_FALSE(slm == slmOtherEntanglement);
}
TEST(ArchitectureTest, InvalidAODId) {
  nlohmann::json spec = R"({
  "name": "invalid_architecture",
  "storage_zones": [{
    "slms": [{
      "id": 0,
      "site_separation": [3, 3],
      "r": 20,
      "c": 20,
      "location": [0, 0]}],
    "offset": [0, 0],
    "dimension": [60, 60]
  }],
  "entanglement_zones": [{
    "zone_id": 0,
    "slms": [
      {
        "id": 1,
        "site_separation": [12, 10],
        "r": 4,
        "c": 4,
        "location": [5, 70]
      },
      {
        "id": 2,
        "site_separation": [12, 10],
        "r": 4,
        "c": 4,
        "location": [7, 70]
      }],
    "offset": [5, 70],
    "dimension": [50, 40]
  }],
  "aods":[{"id": "one", "site_separation": 2, "r": 20, "c": 20}],
  "rydberg_range": [[[0, 0], [2, 1]]]
})"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, MissingAODId) {
  nlohmann::json spec = R"({
  "name": "invalid_architecture",
  "storage_zones": [{
    "slms": [{
      "id": 0,
      "site_separation": [3, 3],
      "r": 20,
      "c": 20,
      "location": [0, 0]}],
    "offset": [0, 0],
    "dimension": [60, 60]
  }],
  "entanglement_zones": [{
    "zone_id": 0,
    "slms": [
      {
        "id": 1,
        "site_separation": [12, 10],
        "r": 4,
        "c": 4,
        "location": [5, 70]
      },
      {
        "id": 2,
        "site_separation": [12, 10],
        "r": 4,
        "c": 4,
        "location": [7, 70]
      }],
    "offset": [5, 70],
    "dimension": [50, 40]
  }],
  "aods":[{"site_separation": 2, "r": 20, "c": 20}],
  "rydberg_range": [[[0, 0], [2, 1]]]
})"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, InvalidAODSeparation) {
  nlohmann::json spec = R"({
  "name": "invalid_architecture",
  "storage_zones": [{
    "slms": [{
      "id": 0,
      "site_separation": [3, 3],
      "r": 20,
      "c": 20,
      "location": [0, 0]}],
    "offset": [0, 0],
    "dimension": [60, 60]
  }],
  "entanglement_zones": [{
    "zone_id": 0,
    "slms": [
      {
        "id": 1,
        "site_separation": [12, 10],
        "r": 4,
        "c": 4,
        "location": [5, 70]
      },
      {
        "id": 2,
        "site_separation": [12, 10],
        "r": 4,
        "c": 4,
        "location": [7, 70]
      }],
    "offset": [5, 70],
    "dimension": [50, 40]
  }],
  "aods":[{"id": 0, "site_separation": "2 um", "r": 20, "c": 20}],
  "rydberg_range": [[[0, 0], [2, 1]]]
})"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, MissingAODSeparation) {
  nlohmann::json spec = R"({
  "name": "invalid_architecture",
  "storage_zones": [{
    "slms": [{
      "id": 0,
      "site_separation": [3, 3],
      "r": 20,
      "c": 20,
      "location": [0, 0]}],
    "offset": [0, 0],
    "dimension": [60, 60]
  }],
  "entanglement_zones": [{
    "zone_id": 0,
    "slms": [
      {
        "id": 1,
        "site_separation": [12, 10],
        "r": 4,
        "c": 4,
        "location": [5, 70]
      },
      {
        "id": 2,
        "site_separation": [12, 10],
        "r": 4,
        "c": 4,
        "location": [7, 70]
      }],
    "offset": [5, 70],
    "dimension": [50, 40]
  }],
  "aods":[{"id": 0, "r": 20, "c": 20}],
  "rydberg_range": [[[0, 0], [2, 1]]]
})"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, InvalidAODRows) {
  nlohmann::json spec = R"({
  "name": "invalid_architecture",
  "storage_zones": [{
    "slms": [{
      "id": 0,
      "site_separation": [3, 3],
      "r": 20,
      "c": 20,
      "location": [0, 0]}],
    "offset": [0, 0],
    "dimension": [60, 60]
  }],
  "entanglement_zones": [{
    "zone_id": 0,
    "slms": [
      {
        "id": 1,
        "site_separation": [12, 10],
        "r": 4,
        "c": 4,
        "location": [5, 70]
      },
      {
        "id": 2,
        "site_separation": [12, 10],
        "r": 4,
        "c": 4,
        "location": [7, 70]
      }],
    "offset": [5, 70],
    "dimension": [50, 40]
  }],
  "aods":[{"id": 0, "site_separation": 2, "r": "twenty", "c": 20}],
  "rydberg_range": [[[0, 0], [2, 1]]]
})"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, MissingAODRows) {
  nlohmann::json spec = R"({
  "name": "invalid_architecture",
  "storage_zones": [{
    "slms": [{
      "id": 0,
      "site_separation": [3, 3],
      "r": 20,
      "c": 20,
      "location": [0, 0]}],
    "offset": [0, 0],
    "dimension": [60, 60]
  }],
  "entanglement_zones": [{
    "zone_id": 0,
    "slms": [
      {
        "id": 1,
        "site_separation": [12, 10],
        "r": 4,
        "c": 4,
        "location": [5, 70]
      },
      {
        "id": 2,
        "site_separation": [12, 10],
        "r": 4,
        "c": 4,
        "location": [7, 70]
      }],
    "offset": [5, 70],
    "dimension": [50, 40]
  }],
  "aods":[{"id": 0, "site_separation": 2, "c": 20}],
  "rydberg_range": [[[0, 0], [2, 1]]]
})"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, InvalidAODColumns) {
  nlohmann::json spec = R"({
  "name": "invalid_architecture",
  "storage_zones": [{
    "slms": [{
      "id": 0,
      "site_separation": [3, 3],
      "r": 20,
      "c": 20,
      "location": [0, 0]}],
    "offset": [0, 0],
    "dimension": [60, 60]
  }],
  "entanglement_zones": [{
    "zone_id": 0,
    "slms": [
      {
        "id": 1,
        "site_separation": [12, 10],
        "r": 4,
        "c": 4,
        "location": [5, 70]
      },
      {
        "id": 2,
        "site_separation": [12, 10],
        "r": 4,
        "c": 4,
        "location": [7, 70]
      }],
    "offset": [5, 70],
    "dimension": [50, 40]
  }],
  "aods":[{"id": 0, "site_separation": 2, "r": 20, "c": "twenty"}],
  "rydberg_range": [[[0, 0], [2, 1]]]
})"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, MissingAODColumns) {
  nlohmann::json spec = R"({
  "name": "invalid_architecture",
  "storage_zones": [{
    "slms": [{
      "id": 0,
      "site_separation": [3, 3],
      "r": 20,
      "c": 20,
      "location": [0, 0]}],
    "offset": [0, 0],
    "dimension": [60, 60]
  }],
  "entanglement_zones": [{
    "zone_id": 0,
    "slms": [
      {
        "id": 1,
        "site_separation": [12, 10],
        "r": 4,
        "c": 4,
        "location": [5, 70]
      },
      {
        "id": 2,
        "site_separation": [12, 10],
        "r": 4,
        "c": 4,
        "location": [7, 70]
      }],
    "offset": [5, 70],
    "dimension": [50, 40]
  }],
  "aods":[{"id": 0, "site_separation": 2, "r": 20}],
  "rydberg_range": [[[0, 0], [2, 1]]]
})"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
} // namespace na::zoned
