/*
 * Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
 * Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
 * All rights reserved.
 *
 * SPDX-License-Identifier: MIT
 *
 * Licensed under the MIT License
 */

#include "ir/QuantumComputation.hpp"
#include "na/ir/NAComputation.hpp"
#include "na/ir/entities/Location.hpp"
#include "na/ir/operations/NAComputationOperation.hpp"
#include "na/zoned/Architecture.hpp"
#include "na/zoned/Compiler.hpp"

#include <algorithm>
#include <cstddef>
#include <fstream>
#include <gmock/gmock-matchers.h>
#include <gtest/gtest.h>
#include <iterator>
#include <nlohmann/json.hpp>
#include <ranges>
#include <set>
#include <stdexcept>
#include <vector>

namespace na::zoned {
template <typename Compiler>
class InitialPlacementTest : public ::testing::Test {};
using Compilers =
    ::testing::Types<RoutingAgnosticCompiler, RoutingAwareCompiler>;
TYPED_TEST_SUITE(InitialPlacementTest, Compilers);

TYPED_TEST(InitialPlacementTest, FillsBothStorageArrays) {
  for (const bool reverseRows : {false, true}) {
    SCOPED_TRACE(::testing::Message() << "reverseRows = " << reverseRows);
    auto spec = nlohmann::json::parse(std::ifstream(TEST_TWO_STORAGE_ARRAYS));
    // Offset the second storage grid and leave room for two parallel CZ gates.
    spec["storage_zones"][0]["slms"][1]["location"][0] = 12;
    for (auto& slm : spec["entanglement_zones"][0]["slms"]) {
      slm["r"] = 2;
    }
    spec["rydberg_range"][0][1][1] = 38;
    if (!reverseRows) {
      // Move both storage arrays below the entanglement zone.
      spec["storage_zones"][0]["slms"][0]["location"][1] = 50;
      spec["storage_zones"][0]["slms"][1]["location"][1] = 46;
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
  const auto arch = Architecture::fromJSONFile(TEST_TWO_STORAGE_ARRAYS);
  // Only the second array has vacancies after the first CZ. The next CZ
  // pairs an atom on that array with one on the first array.
  qc::QuantumComputation circuit(12);
  circuit.cz(8, 9);
  circuit.cz(9, 0);
  const auto program = TypeParam(arch).compile(circuit);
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
    const auto location = program.getLocationOfAtomAfterOperation(*atom, last);
    EXPECT_EQ(sites.erase(location), 1U);
  }
}

TEST(InitialStoragePlacementTest, InvalidFillings) {
  auto spec = nlohmann::json::parse(std::ifstream(TEST_TWO_STORAGE_ARRAYS));
  auto& secondArray = spec["storage_zones"][0]["slms"][1];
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
  rejects({{0, 0, 0}, {2, 0, 0}}, "entanglement zone");
  rejects({{0, 0, 0}, {0, 0, 0}}, "Multiple qubits occupy");
}

TEST(InitialStoragePlacementTest, OnlyReferencedIDsMustBeUnique) {
  auto spec = nlohmann::json::parse(std::ifstream(TEST_TWO_STORAGE_ARRAYS));
  spec["entanglement_zones"][0]["slms"][0]["id"] = 1;
  const auto arch = Architecture::fromJSON(spec);
  RoutingAwareCompiler compiler(arch);
  const qc::QuantumComputation circuit(1);
  const std::vector<SiteAddress> ambiguous{{1, 0, 0}};
  EXPECT_THAT([&] { (void)compiler.compile(circuit, ambiguous); },
              ::testing::ThrowsMessage<std::invalid_argument>(
                  ::testing::HasSubstr("Ambiguous SLM ID 1")));
  EXPECT_THAT(
      compiler.compile(circuit, std::vector<SiteAddress>{{0, 0, 0}}).toString(),
      ::testing::HasSubstr("atom (2.000, 8.000) atom0"));
  EXPECT_THAT(compiler.compile(circuit).toString(),
              ::testing::HasSubstr("atom (2.000, 11.000) atom0"));
}
} // namespace na::zoned
