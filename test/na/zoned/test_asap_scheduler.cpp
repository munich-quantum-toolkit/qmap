/*
 * Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
 * Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
 * All rights reserved.
 *
 * SPDX-License-Identifier: MIT
 *
 * Licensed under the MIT License
 */

#include "ir/operations/CompoundOperation.hpp"
#include "ir/operations/Control.hpp"
#include "ir/operations/StandardOperation.hpp"
#include "na/zoned/scheduler/ASAPScheduler.hpp"

#include <gmock/gmock-matchers.h>
#include <gmock/gmock-more-matchers.h>
#include <gtest/gtest.h>
#include <limits>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <utility>
#include <vector>

namespace testing {
// NOLINTNEXTLINE(modernize-use-trailing-return-type)
MATCHER_P(RefEq, value, "") { return arg.get() == value; }
} // namespace testing
namespace na::zoned {
class ASAPSchedulerScheduleTest : public ::testing::Test {
protected:
  Architecture architecture;
  ASAPScheduler::Config config{.maxFillingFactor = .8};
  ASAPScheduler scheduler;
  ASAPSchedulerScheduleTest()
      : architecture(Architecture::fromFile(TEST_GRID_ARCHITECTURE)),
        scheduler(architecture, config) {}
};
TEST_F(ASAPSchedulerScheduleTest, NoGate) {
  qc::QuantumComputation qc;
  const auto& [singleQubitGateLayers, twoQubitGateLayers] =
      scheduler.schedule(qc);
  EXPECT_THAT(singleQubitGateLayers, ::testing::IsEmpty());
  EXPECT_THAT(twoQubitGateLayers, ::testing::IsEmpty());
}
TEST_F(ASAPSchedulerScheduleTest, SingleQubitGate) {
  //    ┌───────┐
  // q: ┤ Rz(π) ├
  //    └───────┘
  qc::QuantumComputation qc(1);
  qc.rz(qc::PI, 0);
  const auto& [singleQubitGateLayers, twoQubitGateLayers] =
      scheduler.schedule(qc);
  EXPECT_THAT(singleQubitGateLayers,
              ::testing::ElementsAre(::testing::ElementsAre(::testing::RefEq(
                  static_cast<qc::StandardOperation&>(*qc.at(0))))));
  EXPECT_THAT(twoQubitGateLayers, ::testing::IsEmpty());
}
TEST_F(ASAPSchedulerScheduleTest, TwoQubitGate) {
  // q_0: ─■─
  //       │
  // q_1: ─■─
  qc::QuantumComputation qc(2);
  qc.cz(0, 1);
  const auto& [singleQubitGateLayers, twoQubitGateLayers] =
      scheduler.schedule(qc);
  EXPECT_THAT(
      singleQubitGateLayers,
      ::testing::ElementsAre(::testing::IsEmpty(), ::testing::IsEmpty()));
  EXPECT_THAT(twoQubitGateLayers,
              ::testing::UnorderedElementsAre(::testing::ElementsAre(
                  ::testing::UnorderedElementsAre(0U, 1U))));
}
TEST_F(ASAPSchedulerScheduleTest, SingleQubitSandwich) {
  // q_0: ──────────■──────────
  //      ┌───────┐ │ ┌───────┐
  // q_1: ┤ Rz(π) ├─■─┤ Rz(π) ├
  //      └───────┘   └───────┘
  qc::QuantumComputation qc(2);
  qc.rz(qc::PI, 1);
  qc.cz(0, 1);
  qc.rz(qc::PI, 1);
  const auto& [singleQubitGateLayers, twoQubitGateLayers] =
      scheduler.schedule(qc);
  EXPECT_THAT(singleQubitGateLayers,
              ::testing::ElementsAre(
                  ::testing::ElementsAre(::testing::RefEq(
                      static_cast<qc::StandardOperation&>(*qc.at(0)))),
                  ::testing::ElementsAre(::testing::RefEq(
                      static_cast<qc::StandardOperation&>(*qc.at(2))))));
  EXPECT_THAT(twoQubitGateLayers,
              ::testing::ElementsAre(::testing::UnorderedElementsAre(
                  ::testing::UnorderedElementsAre(0U, 1U))));
}
TEST_F(ASAPSchedulerScheduleTest, TwoQubitSequence) {
  // q_0: ─■───────
  //       │
  // q_1: ─■──■────
  //          │
  // q_2: ────■──■─
  //             │
  // q_3: ───────■─
  qc::QuantumComputation qc(4);
  qc.cz(0, 1);
  qc.cz(1, 2);
  qc.cz(2, 3);
  const auto& [singleQubitGateLayers, twoQubitGateLayers] =
      scheduler.schedule(qc);
  EXPECT_THAT(singleQubitGateLayers, ::testing::SizeIs(4));
  EXPECT_THAT(singleQubitGateLayers, ::testing::Each(::testing::IsEmpty()));
  EXPECT_THAT(
      twoQubitGateLayers,
      ::testing::ElementsAre(::testing::UnorderedElementsAre(
                                 ::testing::UnorderedElementsAre(0U, 1U)),
                             ::testing::UnorderedElementsAre(
                                 ::testing::UnorderedElementsAre(1U, 2U)),
                             ::testing::UnorderedElementsAre(
                                 ::testing::UnorderedElementsAre(2U, 3U))));
}
TEST_F(ASAPSchedulerScheduleTest, Mixed) {
  //            INPUT ORDER                         SCHEDULED ORDER
  // q_0: ─■─────────────────────────  >>>  ─────────░─■─░─────────░───░─
  //       │ ┌───────┐                 >>>           ░ │ ░┌───────┐░   ░
  // q_1: ─■─┤ Rz(π) ├─────────────■─  >>>  ─────────░─■─░┤ Rz(π) ├░─■─░─
  //         └───────┘┌───────┐    │   >>>  ┌───────┐░   ░└───────┘░ │ ░
  // q_2: ────────────┤ Rz(π) ├─■──■─  >>>  ┤ Rz(π) ├░─■─░─────────░─■─░─
  //                  └───────┘ │      >>>  └───────┘░ │ ░         ░   ░
  // q_3: ──────────────────────■────  >>>  ─────────░─■─░─────────░───░─
  qc::QuantumComputation qc(4);
  qc.cz(0, 1);
  qc.rz(qc::PI, 1);
  qc.rz(qc::PI, 2);
  qc.cz(2, 3);
  qc.cz(1, 2);
  const auto& [singleQubitGateLayers, twoQubitGateLayers] =
      scheduler.schedule(qc);
  EXPECT_THAT(singleQubitGateLayers,
              ::testing::ElementsAre(
                  ::testing::ElementsAre(::testing::RefEq(
                      static_cast<qc::StandardOperation&>(*qc.at(2)))),
                  ::testing::ElementsAre(::testing::RefEq(
                      static_cast<qc::StandardOperation&>(*qc.at(1)))),
                  ::testing::IsEmpty()));
  EXPECT_THAT(
      twoQubitGateLayers,
      ::testing::ElementsAre(::testing::UnorderedElementsAre(
                                 ::testing::UnorderedElementsAre(0U, 1U),
                                 ::testing::UnorderedElementsAre(2U, 3U)),
                             ::testing::UnorderedElementsAre(
                                 ::testing::UnorderedElementsAre(1U, 2U))));
}
TEST_F(ASAPSchedulerScheduleTest, Barrier) {
  // q_0: ─■─────────░───
  //       │┌───────┐░
  // q_1: ─■┤ Rz(π) ├░───
  //        └───────┘░
  // q_2: ───────────░─■─
  //                 ░ │
  // q_3: ───────────░─■─
  qc::QuantumComputation qc(4);
  qc.cz(0, 1);
  qc.rz(qc::PI, 1);
  qc.barrier();
  qc.cz(2, 3);
  const auto& [singleQubitGateLayers, twoQubitGateLayers] =
      scheduler.schedule(qc);
  EXPECT_THAT(singleQubitGateLayers,
              ::testing::ElementsAre(
                  ::testing::IsEmpty(),
                  ::testing::ElementsAre(::testing::RefEq(
                      static_cast<qc::StandardOperation&>(*qc.at(1)))),
                  ::testing::IsEmpty()));
  EXPECT_THAT(
      twoQubitGateLayers,
      ::testing::ElementsAre(::testing::UnorderedElementsAre(
                                 ::testing::UnorderedElementsAre(0U, 1U)),
                             ::testing::UnorderedElementsAre(
                                 ::testing::UnorderedElementsAre(2U, 3U))));
}
TEST_F(ASAPSchedulerScheduleTest, NonGlobalBarrier) {
  // q_0: ─░─
  //
  // q_1: ───
  qc::QuantumComputation qc(2);
  qc.emplace_back<qc::StandardOperation>(0, qc::Barrier);
  EXPECT_THROW(std::ignore = scheduler.schedule(qc), std::invalid_argument);
}
TEST_F(ASAPSchedulerScheduleTest, NonGlobalCompound) {
  qc::QuantumComputation qc(2);
  qc.emplace_back<qc::CompoundOperation>();
  EXPECT_THROW(std::ignore = scheduler.schedule(qc), std::invalid_argument);
  qc.clear();
  qc::CompoundOperation compoundOp;
  compoundOp.emplace_back<qc::StandardOperation>(0, qc::RY,
                                                 std::vector{qc::PI_2});
  qc.emplace_back<qc::CompoundOperation>(compoundOp);
  EXPECT_THROW(std::ignore = scheduler.schedule(qc), std::invalid_argument);
}
TEST_F(ASAPSchedulerScheduleTest, OutOfRangeQubit) {
  qc::QuantumComputation qc(2);
  qc.emplace_back<qc::StandardOperation>(2, qc::X);
  EXPECT_THROW(std::ignore = scheduler.schedule(qc), std::out_of_range);
  qc.clear();
  qc.emplace_back<qc::StandardOperation>(qc::Control{2}, 0, qc::Z);
  EXPECT_THROW(std::ignore = scheduler.schedule(qc), std::out_of_range);
}
TEST_F(ASAPSchedulerScheduleTest, UnsupportedCXGate) {
  qc::QuantumComputation qc(2);
  qc.cx(0, 1);
  EXPECT_THROW(std::ignore = scheduler.schedule(qc), std::invalid_argument);
}
TEST_F(ASAPSchedulerScheduleTest, FullEntanglementZone) {
  qc::QuantumComputation qc(26);
  for (qc::Qubit i = 0; i < 13; ++i) {
    qc.cz(2 * i, 2 * i + 1);
  }
  const auto& [singleQubitGateLayers, twoQubitGateLayers] =
      scheduler.schedule(qc);
  EXPECT_THAT(singleQubitGateLayers, ::testing::SizeIs(3));
  EXPECT_THAT(twoQubitGateLayers, ::testing::SizeIs(2));
  // The four zones together have 2^64 pairs. Any circuit fits in one
  // layer if its gates act on disjoint qubits.
  constexpr auto side = size_t{1} << 31;
  auto spec = architecture.toJSON();
  spec["zones"][0]["to"] = {8 * side + 5, 2 * side};
  spec["array_pairs"].clear();
  for (size_t i = 0; i < 4; ++i) {
    auto& arrays = spec["array_pairs"][i]["arrays"];
    for (const auto offset : {0U, 1U}) {
      arrays.push_back({{"id", 2 * i + offset + 1},
                        {"origin", {2 * side * i + offset + 5, 70}},
                        {"rows", side},
                        {"columns", side},
                        {"spacing", {2, 1}}});
    }
  }
  const auto large = Architecture::fromJSON(spec);
  const ASAPScheduler full(large, {.maxFillingFactor = 1.0});
  EXPECT_THAT(full.schedule(qc).twoQubitLayers, ::testing::SizeIs(1));
}
TEST(ASAPSchedulerConfigTest, InvalidMaxFillingFactor) {
  const auto architecture = Architecture::fromFile(TEST_GRID_ARCHITECTURE);
  for (const auto factor :
       {-0.1, 1.1, std::numeric_limits<double>::quiet_NaN()}) {
    EXPECT_THROW(
        ASAPScheduler scheduler(architecture, {.maxFillingFactor = factor}),
        std::invalid_argument);
  }
}
} // namespace na::zoned
