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
#include "na/zoned/Architecture.hpp"
#include "na/zoned/Compiler.hpp"

#include <cstddef>
#include <fstream>
#include <gmock/gmock-matchers.h>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <stdexcept>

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
    if (!reverseRows) {
      // Move both storage arrays below the entanglement zone.
      spec["storage_zones"][0]["slms"][0]["location"][1] = 40;
      spec["storage_zones"][0]["slms"][1]["location"][1] = 36;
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
      const auto program = compiler.compile(qc::QuantumComputation(nQubits));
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
} // namespace na::zoned
