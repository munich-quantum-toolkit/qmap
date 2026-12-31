/*
 * Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
 * Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
 * All rights reserved.
 *
 * SPDX-License-Identifier: MIT
 *
 * Licensed under the MIT License
 */

#include "ir/Definitions.hpp"
#include "ir/QuantumComputation.hpp"
#include "na/ir/NAComputation.hpp"
#include "na/ir/entities/Location.hpp"
#include "na/ir/operations/NAComputationGlobalCZOperation.hpp"
#include "na/ir/operations/NAComputationLoadOperation.hpp"
#include "na/ir/operations/NAComputationLocalRZOperation.hpp"
#include "na/ir/operations/NAComputationOperation.hpp"
#include "na/ir/operations/NAComputationStoreOperation.hpp"
#include "na/zoned/Architecture.hpp"
#include "na/zoned/Compiler.hpp"
#include "na/zoned/Types.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <fstream>
#include <gmock/gmock-matchers.h>
#include <gtest/gtest.h>
#include <initializer_list>
#include <iterator>
#include <nlohmann/json.hpp>
#include <optional>
#include <ranges>
#include <set>
#include <stdexcept>
#include <type_traits>
#include <vector>

namespace na::zoned {
template <typename Compiler>
class InitialPlacementTest : public ::testing::Test {};
using Compilers =
    ::testing::Types<RoutingAgnosticCompiler, RoutingAwareCompiler>;
TYPED_TEST_SUITE(InitialPlacementTest, Compilers);

TYPED_TEST(InitialPlacementTest, AvoidUnintendedCZPairs) {
  typename TypeParam::Config config;
  config.schedulerConfig.maxFillingFactor = 1;
  const auto check = [&](const Architecture& arch, size_t pulses,
                         const std::vector<SiteAddress>& sites = {},
                         std::optional<double> maxDistance = std::nullopt,
                         qc::Qubit idle = 0,
                         std::initializer_list<size_t> stationary = {}) {
    SCOPED_TRACE(::testing::Message()
                 << arch.name << ", radius = " << arch.playback.interaction
                 << ", initial sites = " << sites.size());
    const auto width = sites.empty() ? 4U : sites.size();
    qc::QuantumComputation circuit(width);
    TwoQubitGateLayer expected;
    for (qc::Qubit q = idle; q < width; q += 2) {
      circuit.cz(q, q + 1);
      expected.push_back({q, q + 1});
    }
    circuit.rz(0.5, 3);
    TypeParam compiler(arch, config);
    const NAComputation program = sites.empty()
                                      ? compiler.compile(circuit)
                                      : compiler.compile(circuit, sites);
    const auto [valid, reason] = program.validate();
    ASSERT_TRUE(valid) << reason;
    const auto& atoms = program.getAtoms();
    ASSERT_EQ(atoms.size(), width);
    TwoQubitGateLayer pairs;
    size_t count = 0;
    std::vector<size_t> rotations;
    for (const auto& op : program) {
      if (op->is<NAComputationLocalRZOperation>()) {
        rotations.push_back(count);
      } else if (op->is<NAComputationGlobalCZOperation>()) {
        const auto& zones = op->as<NAComputationGlobalCZOperation>().getZones();
        ASSERT_EQ(zones.size(), 1U);
        const auto location = [&](size_t q) {
          return program.getLocationOfAtomAfterOperation(*atoms[q], *op);
        };
        for (const auto q : stationary) {
          EXPECT_EQ(location(q),
                    program.getInitialLocations().at(atoms[q].get()));
        }
        // Count actual interactions, including pairs at the radius.
        const auto before = pairs.size();
        for (qc::Qubit i = 0; i < atoms.size(); ++i) {
          const auto a = location(i);
          if (maxDistance) {
            const auto start = program.getInitialLocations().at(atoms[i].get());
            EXPECT_LE(Location::distance(start, a), *maxDistance);
          }
          for (qc::Qubit j = i + 1; j < atoms.size(); ++j) {
            const auto b = location(j);
            if (zones.front()->contains(a) && zones.front()->contains(b) &&
                Location::distance(a, b) <= arch.playback.interaction) {
              pairs.push_back({i, j});
            }
          }
        }
        EXPECT_GT(pairs.size(), before);
        ++count;
      }
    }
    EXPECT_EQ(count, pulses);
    EXPECT_THAT(rotations, ::testing::ElementsAre(pulses));
    EXPECT_THAT(pairs, ::testing::UnorderedElementsAreArray(expected));
  };

  // At 10 µm, neighboring pairs in a row or column interact.
  auto grid = Architecture::fromFile(TEST_GRID_ARCHITECTURE);
  grid.playback.interaction = 10;
  check(grid, 1);
  check(grid, 1, {{1, 0, 0}, {2, 0, 0}, {1, 1, 0}, {2, 1, 0}});

  // Both nearby pairs are safe, 13 µm away vertically and at most 2 µm
  // horizontally.
  check(grid, 1, {{0, 19, 6}, {0, 19, 7}, {0, 19, 14}, {0, 19, 15}}, 14);

  auto arch = Architecture::fromFile(TEST_TWO_STORAGE_ARRAYS_ARCHITECTURE);
  check(arch, 1);
  arch.playback.interaction = 10;
  check(arch, 2);

  // With a third column, moving both gates to the ends permits one pulse.
  auto spec = arch.toJSON();
  for (auto& array : spec["array_pairs"][0]["arrays"]) {
    array["columns"] = 3;
  }
  spec["zones"][0]["to"][0] = 30;
  check(Architecture::fromJSON(spec), 1,
        {{2, 0, 1}, {3, 0, 1}, {2, 0, 0}, {3, 0, 0}});

  // The middle pair blocks both ends even if it is on another array.
  auto& zones = spec["array_pairs"];
  for (auto& array : zones[0]["arrays"]) {
    array["columns"] = 1;
  }
  for (const int x : {15, 27}) {
    auto pair = zones.front();
    pair["id"] = x;
    for (auto& array : pair["arrays"]) {
      const auto id = array["id"].get<int>();
      array["id"] = x + id;
      array["origin"][0] = x + 2 * (id - 2);
    }
    zones.push_back(pair);
  }
  std::swap(zones[0], zones[1]);
  check(Architecture::fromJSON(spec), 1);

  // With twelve storage traps each pulse needs at least three gates.
  // Three pulses of three fit, but splitting in half leaves too many idle
  // atoms.
  spec = arch.toJSON();
  spec["distance"]["interaction"] = 22;
  spec["zones"][0]["to"][0] = 102;
  std::vector<SiteAddress> initial;
  for (size_t i = 0; i < 9; ++i) {
    initial.push_back({2, 0, i});
    initial.push_back({3, 0, i});
  }
  for (auto& array : spec["array_pairs"][0]["arrays"]) {
    array["columns"] = 9;
  }
  check(Architecture::fromJSON(spec), 3, initial);

  // At 24 µm, columns 0, 2 and 4 fit only on alternating rows.
  spec["distance"]["interaction"] = 24;
  spec["zones"][0]["to"] = {55, 36};
  for (auto& array : spec["array_pairs"][0]["arrays"]) {
    array["columns"] = 5;
    array["rows"] = 2;
  }
  initial.resize(6);
  check(Architecture::fromJSON(spec), 1, initial);

  // The four corners and the center already fit in one pulse. Splitting
  // would leave at least six atoms idle with only four storage traps.
  spec = grid.toJSON();
  spec["distance"]["interaction"] = 25;
  spec["storage"][0].update({{"rows", 1}, {"columns", 4}});
  for (auto& array : spec["array_pairs"][0]["arrays"]) {
    array.update({{"rows", 5}, {"columns", 5}});
  }
  initial = {{1, 0, 0}, {2, 0, 0}, {1, 0, 4}, {2, 0, 4}, {1, 2, 2},
             {2, 2, 2}, {1, 4, 0}, {2, 4, 0}, {1, 4, 4}, {2, 4, 4}};
  const auto dense = Architecture::fromJSON(spec);
  // Idle atoms beside the first corner must not block the five pairs,
  // even when they occupy both traps.
  auto withIdle = initial;
  withIdle.insert(withIdle.begin(), SiteAddress{1, 1, 1});
  check(dense, 1, withIdle, std::nullopt, 1);

  // The idle atom blocks the center when three active pairs each
  // have only one atom in the entanglement zone.
  auto partial = withIdle;
  partial[3] = {0, 0, 0};
  partial[5] = {0, 0, 1};
  partial[7] = {0, 0, 2};
  check(dense, 1, partial, std::nullopt, 1);

  withIdle.insert(withIdle.begin(), SiteAddress{2, 1, 1});
  check(dense, 1, withIdle, std::nullopt, 2);

  check(dense, 1, initial, 0);

  // Keep the two corner atoms in place when reassigning the other gates.
  spec["storage"][0]["columns"] = 12;
  auto corners = initial;
  size_t col = 0;
  for (const auto q : {0U, 2U, 3U, 4U, 5U, 6U, 8U, 9U}) {
    corners[q] = {0, 0, col++};
  }
  check(Architecture::fromJSON(spec), 1, corners, std::nullopt, 0, {1, 7});

  // The four occupied corners leave the center free for a pair in storage.
  initial[4] = {0, 0, 0};
  initial[5] = {0, 0, 1};
  check(dense, 1, initial);
  initial.insert(initial.begin(), {{1, 1, 1}, {2, 1, 1}});
  check(dense, 1, initial, std::nullopt, 2);
}

TYPED_TEST(InitialPlacementTest, RejectSplitWithoutStorage) {
  auto spec = nlohmann::json::parse(
      std::ifstream(TEST_TWO_STORAGE_ARRAYS_ARCHITECTURE));
  spec["distance"]["interaction"] = 10;
  spec["storage"].erase(1);
  spec["storage"][0].update({{"rows", 1}, {"columns", 1}});
  const auto arch = Architecture::fromJSON(spec);
  typename TypeParam::Config config;
  config.schedulerConfig.maxFillingFactor = 1;
  TypeParam compiler(arch, config);
  const std::vector<SiteAddress> sites{
      {2, 0, 0}, {3, 0, 0}, {2, 0, 1}, {3, 0, 1}};
  qc::QuantumComputation circuit(4);
  circuit.cz(0, 1);
  circuit.cz(2, 3);
  EXPECT_THAT([&] { (void)compiler.compile(circuit, sites); },
              ::testing::ThrowsMessage<std::invalid_argument>(
                  ::testing::HasSubstr("storage")));
}

TYPED_TEST(InitialPlacementTest, FillsBothStorageArrays) {
  for (const bool reverseRows : {false, true}) {
    SCOPED_TRACE(::testing::Message() << "reverseRows = " << reverseRows);
    auto spec = nlohmann::json::parse(
        std::ifstream(TEST_TWO_STORAGE_ARRAYS_ARCHITECTURE));
    // Offset the second storage grid and leave room for two parallel CZ gates.
    spec["storage"][1]["origin"][0] = 12;
    for (auto& slm : spec["array_pairs"][0]["arrays"]) {
      slm["rows"] = 2;
    }
    spec["zones"][0]["to"][1] = 38;
    if (!reverseRows) {
      // Move both storage arrays below the entanglement zone.
      spec["storage"][0]["origin"][1] = 50;
      spec["storage"][1]["origin"][1] = 46;
    }
    const auto architecture = Architecture::fromJSON(spec);
    TypeParam compiler(architecture);
    const auto& a = *architecture.storageZones[0];
    const auto& b = *architecture.storageZones[1];
    const size_t first = reverseRows ? 1 : 0;
    const size_t last = 1 - first;
    const Placement expected{{a, first, 0}, {a, first, 1}, {a, first, 2},
                             {a, first, 3}, {a, last, 0},  {a, last, 1},
                             {a, last, 2},  {a, last, 3},  {b, first, 0},
                             {b, first, 1}, {b, last, 0},  {b, last, 1}};
    for (size_t nQubits = 0; nQubits <= expected.size(); ++nQubits) {
      SCOPED_TRACE(nQubits);
      qc::QuantumComputation circuit(nQubits);
      if (nQubits == expected.size()) {
        circuit.cz(0, 3);
        circuit.cz(4, 10);
      }
      const auto program = compiler.compile(circuit);
      const auto [valid, reason] = program.validate();
      ASSERT_TRUE(valid) << reason;
      ASSERT_EQ(program.getAtomsSize(), nQubits);
      for (size_t q = 0; q < nQubits; ++q) {
        const auto& [slm, row, column] = expected[q];
        const auto [x, y] = architecture.exactSLMLocation(slm, row, column);
        const auto& location =
            program.getInitialLocations().at(program.getAtoms()[q].get());
        EXPECT_EQ(location.x, static_cast<double>(x));
        EXPECT_EQ(location.y, static_cast<double>(y));
      }
    }
    EXPECT_THAT([&] { (void)compiler.compile(qc::QuantumComputation(13)); },
                ::testing::ThrowsMessage<std::invalid_argument>(
                    ::testing::HasSubstr("13 qubits on 12 storage sites")));
  }
}

TYPED_TEST(InitialPlacementTest, ReturnsAtomsWhenNearestArrayIsFull) {
  const auto arch =
      Architecture::fromFile(TEST_TWO_STORAGE_ARRAYS_ARCHITECTURE);
  // Only the second array has vacancies after the first CZ. The next CZ
  // pairs an atom on that array with one on the first array.
  qc::QuantumComputation circuit(12);
  circuit.cz(8, 9);
  circuit.cz(9, 0);
  const std::vector<SiteAddress> supplied{
      {0, 0, 3}, {0, 0, 2}, {0, 0, 1}, {0, 0, 0}, {0, 1, 0}, {0, 1, 1},
      {0, 1, 2}, {0, 1, 3}, {1, 0, 1}, {1, 1, 0}, {1, 1, 1}, {1, 0, 0}};
  TypeParam compiler(arch);
  for (const bool automatic : {true, false}) {
    SCOPED_TRACE(automatic);
    const auto program = automatic ? compiler.compile(circuit)
                                   : compiler.compile(circuit, supplied);
    const auto [valid, reason] = program.validate();
    ASSERT_TRUE(valid) << reason;
    ASSERT_EQ(std::ranges::count(program, "@+ cz zone_cz0",
                                 &NAComputationOperation::toString),
              2);

    // At capacity every storage site must hold exactly one atom at the end.
    std::set<Location> sites;
    ASSERT_EQ(program.getAtomsSize(), 12U);
    for (const auto& location :
         program.getInitialLocations() | std::views::values) {
      sites.insert(location);
    }
    const auto& last = **std::prev(program.end());
    for (const auto& atom : program.getAtoms()) {
      const auto location =
          program.getLocationOfAtomAfterOperation(*atom, last);
      EXPECT_EQ(sites.erase(location), 1U);
    }
  }
}

TYPED_TEST(InitialPlacementTest, ChangesPartnerWithThreeStorageTraps) {
  auto spec = nlohmann::json::parse(
      std::ifstream(TEST_TWO_STORAGE_ARRAYS_ARCHITECTURE));
  auto& storage = spec["storage"];
  storage.erase(1);
  storage[0].update({{"rows", 1}, {"columns", 3}});
  for (auto& slm : spec["array_pairs"][0]["arrays"]) {
    slm["columns"] = 1;
  }
  const auto arch = Architecture::fromJSON(spec);
  const std::set<Location> storageTraps{{2, 8}, {5, 8}, {8, 8}};
  const std::set<Location> pair{{3, 26}, {5, 26}};
  const std::vector<SiteAddress> sites{
      {3, 0, 0}, {2, 0, 0}, {0, 0, 1}, {0, 0, 0}};
  const std::vector<Location> initial{{5, 26}, {3, 26}, {5, 8}, {2, 8}};

  // The reverse order displaces one of the atoms before the first CZ.
  for (const auto partners : {std::array{1U, 2U}, std::array{2U, 1U}}) {
    qc::QuantumComputation circuit(4);
    for (const auto partner : partners) {
      circuit.cz(0, partner);
    }
    const auto check = [&](const NAComputation& program) {
      const auto [valid, reason] = program.validate();
      ASSERT_TRUE(valid) << reason;
      ASSERT_EQ(program.getAtomsSize(), initial.size());
      size_t layer = 0;
      size_t loaded = 0;
      for (const auto& op : program) {
        if (op->is<NAComputationLoadOperation>()) {
          loaded += op->as<NAComputationLoadOperation>().getAtoms().size();
        } else if (op->is<NAComputationStoreOperation>()) {
          loaded -= op->as<NAComputationStoreOperation>().getAtoms().size();
        } else if (op->is<NAComputationGlobalCZOperation>()) {
          ASSERT_LT(layer, partners.size());
          EXPECT_EQ(loaded, 0U);
          const auto& zones =
              op->as<NAComputationGlobalCZOperation>().getZones();
          ASSERT_EQ(zones.size(), 1U);
          for (size_t q = 0; q < initial.size(); ++q) {
            const bool active = q == 0 || q == partners[layer];
            const auto position = program.getLocationOfAtomAfterOperation(
                *program.getAtoms()[q], *op);
            EXPECT_EQ(zones.front()->contains(position), active);
            EXPECT_THAT(active ? pair : storageTraps,
                        ::testing::Contains(position))
                << "CZ layer " << layer << ", qubit " << q;
          }
          ++layer;
        }
      }
      ASSERT_EQ(layer, partners.size());
      EXPECT_EQ(loaded, 0U);
      for (size_t q = 0; q < initial.size(); ++q) {
        const auto& atom = *program.getAtoms()[q];
        EXPECT_EQ(program.getInitialLocations().at(&atom), initial[q]);
        const auto end = program.getLocationOfAtomAfterOperation(
            atom, **std::prev(program.end()));
        EXPECT_TRUE(storageTraps.contains(end) || pair.contains(end)) << end;
      }
    };
    check(TypeParam(arch).compile(circuit, sites));
    if constexpr (std::is_same_v<TypeParam, RoutingAgnosticCompiler>) {
      typename TypeParam::Config config;
      config.layoutSynthesizerConfig.placerConfig.dynamicPlacement = false;
      check(TypeParam(arch, config).compile(circuit, sites));
    }
  }
}

TYPED_TEST(InitialPlacementTest, ParallelGatesAcrossZones) {
  // Both gates prefer the left pair. The other pair is 255 columns away.
  auto spec = nlohmann::json::parse(
      std::ifstream(TEST_TWO_STORAGE_ARRAYS_ARCHITECTURE));
  auto& storage = spec["storage"];
  storage.erase(1);
  storage[0]["columns"] = 257;
  auto& zones = spec["array_pairs"];
  for (auto& slm : zones[0]["arrays"]) {
    slm["columns"] = 1;
  }
  zones.push_back(zones.front());
  zones[1]["id"] = 8;
  zones[1]["arrays"][0].update({{"id", 4}, {"origin", {768, 28}}});
  zones[1]["arrays"][1].update({{"id", 5}, {"origin", {770, 28}}});
  spec["zones"][0].update({{"from", {2, 25}}, {"to", {6, 27}}});
  spec["zones"].push_back({{"id", "zone_cz1"},
                           {"role", "cz"},
                           {"from", {766, 27}},
                           {"to", {772, 29}}});
  const auto arch = Architecture::fromJSON(spec);
  typename TypeParam::Config config;
  if constexpr (std::is_same_v<TypeParam, RoutingAwareCompiler>) {
    // At both ends of the row each atom has a unique nearest return site.
    config.layoutSynthesizerConfig.placerConfig.windowMinWidth = 0;
    config.layoutSynthesizerConfig.placerConfig.windowShare = 0;
  }
  qc::QuantumComputation circuit(4);
  circuit.cz(0, 1);
  circuit.cz(2, 3);
  const std::vector<SiteAddress> stored{
      {0, 0, 3}, {0, 1, 4}, {0, 1, 2}, {0, 0, 2}};
  // Both pairs are occupied, with the wrong partners on opposite arrays.
  const std::vector<SiteAddress> crossed{
      {2, 0, 0}, {4, 0, 0}, {3, 0, 0}, {5, 0, 0}};
  for (const auto& sites : {stored, crossed}) {
    const auto program = TypeParam(arch, config).compile(circuit, sites);
    const auto [valid, reason] = program.validate();
    ASSERT_TRUE(valid) << reason;
    const auto cz = std::ranges::find_if(program, [](const auto& op) {
      return op->template is<NAComputationGlobalCZOperation>();
    });
    ASSERT_NE(cz, program.end());
    const auto location = [&](size_t q) {
      return program.getLocationOfAtomAfterOperation(*program.getAtoms()[q],
                                                     **cz);
    };
    EXPECT_EQ(location(0).y, location(1).y);
    EXPECT_EQ(location(2).y, location(3).y);
    const std::set<Location> targets{location(0), location(1), location(2),
                                     location(3)};
    EXPECT_THAT(targets,
                ::testing::ElementsAre(Location{3, 26}, Location{5, 26},
                                       Location{768, 28}, Location{770, 28}));
  }
}

TEST(InitialStoragePlacementTest, InvalidFillings) {
  auto spec = nlohmann::json::parse(
      std::ifstream(TEST_TWO_STORAGE_ARRAYS_ARCHITECTURE));
  auto& secondArray = spec["storage"][1];
  secondArray["id"] = 17;
  const auto arch = Architecture::fromJSON(spec);
  RoutingAwareCompiler compiler(arch);
  const qc::QuantumComputation circuit(2);
  const auto rejects = [&](const std::vector<SiteAddress>& sites,
                           const char* message) {
    EXPECT_THAT([&] { (void)compiler.compile(circuit, sites); },
                ::testing::ThrowsMessage<std::invalid_argument>(
                    ::testing::HasSubstr(message)));
  };
  rejects({}, "requires 2 sites, got 0");
  rejects({{0, 0, 0}}, "requires 2 sites, got 1");
  rejects({{0, 0, 0}, {0, 0, 1}, {0, 0, 2}}, "requires 2 sites, got 3");
  rejects({{0, 0, 0}, {99, 0, 0}}, "Unknown SLM ID 99");
  rejects({{0, 0, 0}, {0, 2, 0}}, "outside SLM 0");
  rejects({{0, 0, 0}, {17, 0, 2}}, "outside SLM 17");
  rejects({{2, 1, 0}, {0, 0, 0}}, "outside SLM 2");
  rejects({{2, 0, 0}, {2, 0, 0}}, "Multiple qubits occupy");
  rejects({{0, 0, 0}, {0, 0, 0}}, "Multiple qubits occupy");

  const std::vector<SiteAddress> stored{{17, 0, 0}};
  const std::vector<SiteAddress> entangling{{2, 0, 0}};
  EXPECT_EQ(arch.resolveStoragePlacement(stored),
            arch.resolveInitialPlacement(stored));
  EXPECT_THROW((void)arch.resolveStoragePlacement(entangling),
               std::invalid_argument);
}

TEST(InitialStoragePlacementTest, OnlyReferencedIDsMustBeUnique) {
  auto arch = Architecture::fromFile(TEST_TWO_STORAGE_ARRAYS_ARCHITECTURE);
  RoutingAwareCompiler compiler(arch);
  arch.entanglementZones.front()->front().id = 1;
  arch.storageZones.front()->id = 41;
  const qc::QuantumComputation circuit(1);
  const std::vector<SiteAddress> ambiguous{{1, 0, 0}};
  EXPECT_THAT([&] { (void)compiler.compile(circuit, ambiguous); },
              ::testing::ThrowsMessage<std::invalid_argument>(
                  ::testing::HasSubstr("Ambiguous SLM ID 1")));
  EXPECT_THAT(
      [&] {
        (void)compiler.compile(circuit, std::vector<SiteAddress>{{0, 0, 0}});
      },
      ::testing::ThrowsMessage<std::invalid_argument>(
          ::testing::HasSubstr("Unknown SLM ID 0")));
  EXPECT_THAT(compiler.compile(circuit, std::vector<SiteAddress>{{41, 0, 0}})
                  .toString(),
              ::testing::HasSubstr("atom (2.000, 8.000) atom0"));
  EXPECT_THAT(compiler.compile(circuit).toString(),
              ::testing::HasSubstr("atom (2.000, 11.000) atom0"));
}
} // namespace na::zoned
