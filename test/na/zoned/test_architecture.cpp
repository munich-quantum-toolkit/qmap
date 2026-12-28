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

#include <array>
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
constexpr std::string_view architectureJSON = R"({
  "version": 1,
  "name": "full_compute_store_architecture",
  "operation_duration": {"rydberg_gate": 0.36, "single_qubit_gate": 52, "atom_transfer": 15},
  "operation_fidelity": {"rydberg_gate": 0.995, "single_qubit_gate": 0.9997, "atom_transfer": 0.999},
  "qubit_spec": {"T": 1500000.0},
  "storage": [
    {"id": 0, "origin": [0, 0], "rows": 20, "columns": 20, "spacing": [3, 3]}
  ],
  "array_pairs": [
    {"id": 0, "arrays": [
      {"id": 1, "origin": [5, 70], "rows": 4, "columns": 4, "spacing": [12, 10]},
      {"id": 2, "origin": [7, 70], "rows": 4, "columns": 4, "spacing": [12, 10]}
    ]}
  ],
  "zones": [
    {"id": "zone_cz0", "role": "cz", "from": [0, 58], "to": [65, 105]}
  ],
  "aods": [{"id": 0, "rows": 20, "columns": 20, "spacing": 2}],
  "movement": {"max_speed": 30},
  "time": {"load": 1, "store": 1, "ry": 1, "rz": 1, "cz": 1, "unit": "us"},
  "distance": {"interaction": 10, "unit": "um"}
})";
class TwoZoneArchitectureTest : public ::testing::Test {
protected:
  Architecture arch;
  TwoZoneArchitectureTest()
      : arch(Architecture::fromString(architectureJSON)) {}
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
  auto spec = nlohmann::json::parse(architectureJSON);
  spec["zones"][0]["from"][1] = 65;
  auto& storage = spec["storage"];
  storage[0].update(
      {{"rows", 1}, {"columns", 2}, {"spacing", {10, 3}}, {"origin", {0, 60}}});
  storage.push_back(
      R"({"id": 3, "rows": 1, "columns": 1, "spacing": [3, 3], "origin": [5, 59]})"_json);
  const auto arch = Architecture::fromJSON(spec);
  const auto& a = *arch.storageZones[0];
  const auto& b = *arch.storageZones[1];
  // The first array is closer to (5, 70), but the second has the closer trap.
  const auto& gate = arch.entanglementZones[0]->front();
  EXPECT_EQ(arch.nearestStorageSite(gate, 0, 0), (Site{b, 0, 0}));
  EXPECT_EQ(arch.nearestEntanglementSite(a, 0, 1, b, 0, 0),
            arch.nearestEntanglementSite(b, 0, 0, a, 0, 1));
}
TEST_F(TwoZoneArchitectureTest, FailedExportPreservesArchitectureFile) {
  const auto path = arch.name + ".json";
  const auto original = arch.toString();
  ASSERT_NO_THROW(arch.toFile(path));
  const auto id = arch.storageZones.front()->id;
  arch.storageZones.front()->id = arch.entanglementZones.front()->front().id;
  EXPECT_THROW(arch.toFile(path), std::invalid_argument);
  arch.storageZones.front()->id = id;
  auto& pitch = arch.storageZones.front()->siteSeparation.first;
  const auto originalPitch = std::exchange(pitch, 0);
  EXPECT_THROW(arch.toFile(path), std::invalid_argument);
  pitch = originalPitch;
  arch.playback.interaction = 1;
  EXPECT_THROW(arch.toFile(path), std::invalid_argument);
  arch.playback.interaction = 10;
  arch.playback.maxSpeed = 1e-20;
  EXPECT_THROW(arch.toFile(path), std::invalid_argument);
  arch.playback.maxSpeed = 30;
  arch.operationDurations->timeRydbergGate =
      std::numeric_limits<double>::infinity();
  EXPECT_THROW(arch.toFile(path), std::invalid_argument);
  std::ostringstream contents;
  contents << std::ifstream(path).rdbuf();
  EXPECT_EQ(contents.str(), original);
  std::filesystem::remove(path);
}
TEST_F(TwoZoneArchitectureTest, ArchitectureFileErrors) {
  const auto path =
      (std::filesystem::path(TEST_FOUR_ATOMS_ARCHITECTURE) / "missing")
          .string();
  EXPECT_THAT([&] { return Architecture::fromFile(path); },
              ::testing::ThrowsMessage<std::invalid_argument>(
                  ::testing::HasSubstr(path)));
  EXPECT_THAT(
      [&] { arch.toFile(path); },
      ::testing::ThrowsMessage<std::runtime_error>(::testing::HasSubstr(path)));
}
TEST(ArchitectureTest, ExportEmptyArchitecture) {
  EXPECT_THROW(std::ignore = Architecture{}.toString(), std::runtime_error);
}
TEST(ArchitectureTest, MultipleCZTargets) {
  auto spec = nlohmann::json::parse(architectureJSON);
  spec["zones"][0]["to"][1] = 85;
  spec["zones"].push_back(
      {{"id", "second"}, {"role", "cz"}, {"from", {0, 86}}, {"to", {65, 105}}});
  const auto arch = Architecture::fromJSON(spec);
  EXPECT_EQ(arch.toJSON()["zones"], spec["zones"]);
}
TEST_F(TwoZoneArchitectureTest, ImportCompilerSettings) {
  arch.operationDurations->timeRydbergGate = 1e-8;
  const auto imported = Architecture::fromString(arch.toString());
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
  auto original = Architecture::fromFile(TEST_TWO_STORAGE_ARRAYS_ARCHITECTURE);
  original.playback.maxSpeed = 17.5;
  original.storageZones[0]->id = std::numeric_limits<size_t>::max();
  std::swap(original.storageZones[0], original.storageZones[1]);
  const auto imported = Architecture::fromString(original.toString());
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

TEST(ArchitectureTest, RejectInvalidArchitecture) {
  const auto original = nlohmann::json::parse(architectureJSON);
  for (const auto& patch : R"([
    {"version":null}, {"version":2}, {"name":false}, {"name":null},
    {"storage":null}, {"array_pairs":[]}, {"array_pairs":[{"arrays":[]}]},
    {"zones":[]}, {"zones":null}, {"zones":[{"id":"a","role":"cz","from":[1,2],"to":[0,1]}]},
    {"traps":[]}, {"native_gate":{}}, {"aods":{}}, {"movement":{"max_speed":0}},
    {"movement":{"max_speed":1e-20}}, {"movement":{"max_speed":1e20}},
    {"time":{"unit":"ns"}}, {"distance":{"unit":"nm"}},
    {"distance":{"interaction":1}}, {"distance":{"interaction":false}},
    {"qubit_spec":0}, {"qubit_spec":{"T":"bad"}}, {"qubit_spec":{"T":null}}
  ])"_json) {
    SCOPED_TRACE(patch.dump());
    auto spec = original;
    spec.merge_patch(patch);
    EXPECT_THROW((void)Architecture::fromJSON(spec), std::invalid_argument);
  }
  for (const auto* id :
       {"atom0", "global", "bad name", "true_zone", "1cz", ""}) {
    auto spec = original;
    spec["zones"][0]["id"] = id;
    EXPECT_THROW((void)Architecture::fromJSON(spec), std::invalid_argument);
  }
  auto spec = original;
  spec["zones"][0]["role"] = "storage";
  EXPECT_THROW((void)Architecture::fromJSON(spec), std::invalid_argument);
  spec = original;
  spec["zones"].push_back(original["zones"][0]);
  EXPECT_THROW((void)Architecture::fromJSON(spec), std::invalid_argument);
  spec = original;
  spec["storage"][0]["id"] = 1;
  EXPECT_THROW((void)Architecture::fromJSON(spec), std::invalid_argument);
  EXPECT_THROW((void)Architecture::fromString("{"), std::invalid_argument);
  auto duplicate = original.dump();
  duplicate.insert(1, R"("native_gates":{"cz":false,"cz":true},)");
  EXPECT_THAT([&] { return Architecture::fromString(duplicate); },
              ::testing::ThrowsMessage<std::invalid_argument>(
                  ::testing::HasSubstr("Duplicate architecture property: cz")));
}

TEST(ArchitectureTest, InteractionRadius) {
  auto spec = nlohmann::json::parse(architectureJSON);
  auto& pair = spec["array_pairs"][0]["arrays"];
  // The maximum x and y offsets occur at different ends of their axes.
  pair[1]["origin"] = {7, 78};
  pair[1]["spacing"] = {14, 8};
  EXPECT_THROW((void)Architecture::fromJSON(spec), std::invalid_argument);
  spec["distance"]["interaction"] = 12;
  EXPECT_NO_THROW((void)Architecture::fromJSON(spec));
  spec["distance"]["interaction"] = 10;
  spec["native_gates"] = {{"cz", false}};
  EXPECT_NO_THROW((void)Architecture::fromJSON(spec));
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
TEST(ArchitectureTest, InvalidCalibration) {
  for (const auto* block : {"operation_duration", "operation_fidelity"}) {
    auto spec = nlohmann::json::parse(architectureJSON);
    for (const auto* key :
         {"rydberg_gate", "atom_transfer", "single_qubit_gate"}) {
      auto invalid = spec;
      invalid[block].erase(key);
      EXPECT_THROW((void)Architecture::fromJSON(invalid),
                   std::invalid_argument);
      invalid[block][key] = "invalid";
      EXPECT_THROW((void)Architecture::fromJSON(invalid),
                   std::invalid_argument);
    }
    spec[block] = 0;
    EXPECT_THROW((void)Architecture::fromJSON(spec), std::invalid_argument);
  }
}
TEST(ArchitectureTest, InvalidStorage) {
  auto spec = nlohmann::json::parse(architectureJSON);
  auto& slms = spec["storage"];
  for (const auto count : {-1, 0}) {
    slms[0]["rows"] = count;
    EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
                 std::invalid_argument);
  }
  slms[0]["rows"] = 2;
  slms[0]["spacing"][0] = 0;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
  slms[0]["spacing"][0] = 3;
  slms[0]["columns"] = std::numeric_limits<size_t>::max();
  EXPECT_THROW((void)Architecture::fromJSON(spec), std::invalid_argument);
  slms.clear();
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
  // Each array has 2^62 sites. The fourth brings the total to 2^64.
  constexpr auto side = size_t{1} << 31;
  for (size_t i = 0; i < 4; ++i) {
    slms.push_back({{"id", i + 3},
                    {"origin", {i * side, 200}},
                    {"rows", side},
                    {"columns", side},
                    {"spacing", {1, 1}}});
  }
  EXPECT_THROW((void)Architecture::fromJSON(spec), std::invalid_argument);
  spec["storage"] = R"([{}])"_json;
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
  spec["storage"] = nlohmann::json::array();
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
  spec["storage"] = nlohmann::json::object();
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
  spec.erase("storage");
  EXPECT_THROW(std::ignore = Architecture::fromJSON(spec),
               std::invalid_argument);
}
TEST(ArchitectureTest, SharedStorageCoordinates) {
  auto spec = nlohmann::json::parse(architectureJSON);
  auto& slms = spec["storage"];
  slms.push_back(
      R"({"id": 3, "rows": 2, "columns": 2, "spacing": [4, 2], "origin": [53, 55]})"_json);
  // Only the last site of each array coincides.
  EXPECT_THAT([&] { (void)Architecture::fromJSON(spec); },
              ::testing::ThrowsMessage<std::invalid_argument>(
                  ::testing::HasSubstr("share site (57, 57)")));
  // The arrays may share columns if their sites have distinct y-coordinates.
  slms[1]["origin"][1] = 53;
  EXPECT_NO_THROW(std::ignore = Architecture::fromJSON(spec));
}
TEST(ArchitectureTest, InterleavedArrays) {
  auto spec = nlohmann::json::parse(architectureJSON);
  auto& storage = spec["storage"];
  storage.push_back(
      R"({"id": 3, "rows": 1, "columns": 2, "spacing": [5, 2], "origin": [2, 0]})"_json);
  // Overlapping bounds, but neither 2 nor 7 lies on a column of the first grid.
  EXPECT_NO_THROW((void)Architecture::fromJSON(spec));
  storage[1]["columns"] = 3;
  EXPECT_THAT([&] { (void)Architecture::fromJSON(spec); },
              ::testing::ThrowsMessage<std::invalid_argument>(
                  ::testing::HasSubstr("share site (12, 0)")));
}

TEST(ArchitectureTest, ExactTrapCoordinates) {
  auto spec = nlohmann::json::parse(architectureJSON);
  spec["storage"][0]["origin"][0] = 9007199254740993ULL;
  EXPECT_THROW((void)Architecture::fromJSON(spec), std::invalid_argument);
}

TEST(ArchitectureTest, TiledCZCoverage) {
  auto spec = nlohmann::json::parse(architectureJSON);
  auto& zones = spec["zones"];
  zones[0]["to"][1] = 80;
  zones.push_back(
      {{"id", "second"}, {"role", "cz"}, {"from", {0, 90}}, {"to", {65, 105}}});
  EXPECT_NO_THROW((void)Architecture::fromJSON(spec));
  zones[0]["to"][0] = 19;
  zones.push_back(
      {{"id", "third"}, {"role", "cz"}, {"from", {29, 70}}, {"to", {65, 80}}});
  EXPECT_NO_THROW((void)Architecture::fromJSON(spec));
  zones[2]["to"][1] = 79;
  EXPECT_THROW((void)Architecture::fromJSON(spec), std::invalid_argument);
  zones[2]["to"][1] = 80;
  zones[1]["from"][1] = 91;
  EXPECT_THROW((void)Architecture::fromJSON(spec), std::invalid_argument);
}

TEST(ArchitectureTest, PairedTraps) {
  auto spec = nlohmann::json::parse(architectureJSON);
  auto& pair = spec["array_pairs"][0]["arrays"];
  for (const auto* dimension : {"rows", "columns"}) {
    pair[1][dimension] = 3;
    EXPECT_THROW((void)Architecture::fromJSON(spec), std::invalid_argument);
    pair[1][dimension] = 4;
  }
  pair[1]["origin"] = pair[0]["origin"];
  EXPECT_THROW((void)Architecture::fromJSON(spec), std::invalid_argument);

  // Disabling CZ removes the coverage requirement, but traps must stay
  // distinct.
  spec["native_gates"] = {{"cz", false}};
  pair[1]["origin"] = {0, 0};
  EXPECT_THROW((void)Architecture::fromJSON(spec), std::invalid_argument);
}

TEST(ArchitectureTest, CZZoneCoverage) {
  auto spec = nlohmann::json::parse(architectureJSON);
  auto& ranges = spec["zones"];
  ranges.push_back({{"id", "gap"},
                    {"role", "cz"},
                    {"from", {1, 1}},
                    {"to", {2, 2}}}); // Between storage traps.
  EXPECT_NO_THROW((void)Architecture::fromJSON(spec));
  ranges[0]["from"][1] = 57; // The last storage row lies on the boundary.
  EXPECT_THROW((void)Architecture::fromJSON(spec), std::invalid_argument);
  ranges = {
      {{"id", "left"}, {"role", "cz"}, {"from", {0, 58}}, {"to", {5, 105}}}};
  EXPECT_THROW((void)Architecture::fromJSON(spec), std::invalid_argument);
  // Covering each trap separately cannot execute the first pair's CZ.
  ranges.push_back(
      {{"id", "right"}, {"role", "cz"}, {"from", {6, 58}}, {"to", {65, 105}}});
  EXPECT_THROW((void)Architecture::fromJSON(spec), std::invalid_argument);
  spec["native_gates"] = {{"cz", false}};
  EXPECT_NO_THROW((void)Architecture::fromJSON(spec));
}

TEST(ArchitectureTest, InvalidArrayProperties) {
  const auto original = nlohmann::json::parse(architectureJSON);
  for (const auto* group : {"storage", "aods"}) {
    for (const auto* key : {"id", "spacing", "rows", "columns"}) {
      auto spec = original;
      spec[group][0].erase(key);
      EXPECT_THROW((void)Architecture::fromJSON(spec), std::invalid_argument);
      for (const auto& value : R"(["bad",-1,1.5])"_json) {
        spec[group][0][key] = value;
        EXPECT_THROW((void)Architecture::fromJSON(spec), std::invalid_argument);
      }
    }
  }
  auto slm = original["storage"][0];
  slm.erase("origin");
  EXPECT_THROW((void)SLM::fromJSON(slm), std::invalid_argument);
  for (const auto& origin : R"([0,[-1,0],[1.5,0]])"_json) {
    slm["origin"] = origin;
    EXPECT_THROW((void)SLM::fromJSON(slm), std::invalid_argument);
  }
}
TEST(ArchitectureTest, SLMEqualityOperator) {
  const auto slm =
      SLM::fromJSON(nlohmann::json::parse(architectureJSON)["storage"][0]);
  auto other = slm;
  EXPECT_EQ(slm, other);

  ++other.location.first;
  EXPECT_NE(slm, other);
  other = slm;
  ++other.nRows;
  EXPECT_NE(slm, other);
  other = slm;
  ++other.nCols;
  EXPECT_NE(slm, other);
  other = slm;
  ++other.siteSeparation.first;
  EXPECT_NE(slm, other);
  other = slm;
  const std::array<SLM, 2> pair{};
  other.entanglementZone_ = &pair;
  EXPECT_NE(slm, other);
}
} // namespace na::zoned
