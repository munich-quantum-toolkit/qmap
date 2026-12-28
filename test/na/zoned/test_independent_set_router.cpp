/*
 * Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
 * Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
 * All rights reserved.
 *
 * SPDX-License-Identifier: MIT
 *
 * Licensed under the MIT License
 */

#include "na/zoned/layout_synthesizer/router/IndependentSetRouter.hpp"

#include <cstddef>
#include <gmock/gmock-matchers.h>
#include <gmock/gmock-more-matchers.h>
#include <gtest/gtest.h>
#include <map>
#include <optional>
#include <unordered_set>
#include <utility>
#include <vector>

namespace na::zoned {
class IndependentSetRouterRouteTest : public ::testing::Test {
protected:
  Architecture architecture;
  IndependentSetRouter::Config config{
      .method = IndependentSetRouter::Config::Method::STRICT};
  IndependentSetRouter router;
  IndependentSetRouterRouteTest()
      : architecture(Architecture::fromFile(TEST_GRID_ARCHITECTURE)),
        router(architecture, config) {}
};
TEST_F(IndependentSetRouterRouteTest, Empty) {
  EXPECT_THAT(
      router.route(
          std::vector<std::vector<std::tuple<std::reference_wrapper<const SLM>,
                                             size_t, size_t>>>{}),
      ::testing::IsEmpty());
}
TEST_F(IndependentSetRouterRouteTest, Initial) {
  const auto& slm = *architecture.storageZones.front();
  EXPECT_THAT(
      router.route(
          std::vector<std::vector<
              std::tuple<std::reference_wrapper<const SLM>, size_t, size_t>>>{
              {{slm, 0, 0}}}),
      ::testing::IsEmpty());
}
TEST_F(IndependentSetRouterRouteTest, OneLayer) {
  // STORAGE     ...         │ ...         │ ...
  //         18  o o o o ... │ o o o o ... │ o o o o ...
  //         19  0 1 o o ... │ o o o o ... │ 0 1 o o ...
  //                         │  ╲╲         │ ↑ ↑
  // ENTANGLEMENT            │   ↓↓        │  ╲ ╲
  //          0    oo    ... │   01    ... │   oo    ...
  //          1    oo    ... │   oo    ... │   oo    ...
  //               ...       │   ...       │   ...
  const auto& storage = *architecture.storageZones.front();
  const auto& entanglementLeft =
      architecture.entanglementZones.front()->front();
  const auto& entanglementRight =
      architecture.entanglementZones.front()->back();
  EXPECT_THAT(
      router.route(
          std::vector<std::vector<
              std::tuple<std::reference_wrapper<const SLM>, size_t, size_t>>>{
              {{storage, 19, 0}, {storage, 19, 1}},
              {{entanglementLeft, 0, 0}, {entanglementRight, 0, 0}},
              {{storage, 19, 0}, {storage, 19, 1}}}),
      ::testing::ElementsAre(::testing::UnorderedElementsAre(
                                 ::testing::UnorderedElementsAre(0U, 1U)),
                             ::testing::UnorderedElementsAre(
                                 ::testing::UnorderedElementsAre(0U, 1U))));
}
TEST_F(IndependentSetRouterRouteTest, Cross) {
  // STORAGE     ...         │ ...
  //         18  o o o o ... │ o o o o ...
  //         19  0 1 o o ... │ o o o o ...
  //                         │  ╲|
  // ENTANGLEMENT            │   ↓↘
  //          0    oo    ... │   10    ...
  //          1    oo    ... │   oo    ...
  //               ...       │   ...
  const auto& storage = *architecture.storageZones.front();
  const auto& entanglementLeft =
      architecture.entanglementZones.front()->front();
  const auto& entanglementRight =
      architecture.entanglementZones.front()->back();
  const std::vector<Placement> placements{
      {{storage, 19, 0}, {storage, 19, 1}},
      {{entanglementRight, 0, 0}, {entanglementLeft, 0, 0}}};
  EXPECT_THAT(router.route(placements),
              ::testing::ElementsAre(::testing::UnorderedElementsAre(
                  ::testing::UnorderedElementsAre(0U),
                  ::testing::UnorderedElementsAre(1U))));

  // Offsets can reverse the columns when both atoms stay on one row.
  const IndependentSetRouter relaxed(architecture, {.preferSplit = 0.0});
  EXPECT_THAT(relaxed.route(placements),
              ::testing::ElementsAre(::testing::ElementsAre(
                  ::testing::UnorderedElementsAre(0U, 1U))));
  // A single row cannot split into two, even with offsets.
  EXPECT_THAT(
      relaxed.route({placements.front(),
                     {{entanglementRight, 0, 0}, {entanglementLeft, 1, 0}}}),
      ::testing::ElementsAre(::testing::SizeIs(2)));
}
TEST_F(IndependentSetRouterRouteTest, Overtake) {
  // STORAGE     ...         │ ...
  //         18  0 1 o o ... │ o o o o ...
  //         19  2 3 o o ... │ o o o o ...
  //                         │  ╲╲
  // ENTANGLEMENT            │   ↓↓
  //          0    oo    ... │   23    ...
  //          1    oo    ... │   01    ...
  //               ...       │   ...
  const auto& storage = *architecture.storageZones.front();
  const auto& entanglementLeft =
      architecture.entanglementZones.front()->front();
  const auto& entanglementRight =
      architecture.entanglementZones.front()->back();
  EXPECT_THAT(
      router.route(
          std::vector<std::vector<
              std::tuple<std::reference_wrapper<const SLM>, size_t, size_t>>>{
              {{storage, 18, 0},
               {storage, 18, 1},
               {storage, 19, 0},
               {storage, 19, 1}},
              {{entanglementLeft, 1, 0},
               {entanglementRight, 1, 0},
               {entanglementLeft, 0, 0},
               {entanglementRight, 0, 0}}}),
      ::testing::ElementsAre(::testing::UnorderedElementsAre(
          ::testing::UnorderedElementsAre(0U, 1U),
          ::testing::UnorderedElementsAre(2U, 3U))));
}
TEST_F(IndependentSetRouterRouteTest, Array) {
  // STORAGE     ...             │ ...
  //         18  0 1 2 3 o o ... │ o o o o o o ...
  //         19  4 5 6 7 o o ... │ o o o o o o ...
  //                             │  ╲╲   ╲╲
  // ENTANGLEMENT                │   ↓↓    ↘↘
  //          0    oo     oo ... │   01     23 ...
  //          1    oo     oo ... │   45     67 ...
  //               ...           │   ...
  const auto& storage = *architecture.storageZones.front();
  const auto& entanglementLeft =
      architecture.entanglementZones.front()->front();
  const auto& entanglementRight =
      architecture.entanglementZones.front()->back();
  EXPECT_THAT(
      router.route(
          std::vector<std::vector<
              std::tuple<std::reference_wrapper<const SLM>, size_t, size_t>>>{
              {{storage, 18, 0},
               {storage, 18, 1},
               {storage, 18, 2},
               {storage, 18, 3},
               {storage, 19, 0},
               {storage, 19, 1},
               {storage, 19, 2},
               {storage, 19, 3}},
              {{entanglementLeft, 0, 0},
               {entanglementRight, 0, 0},
               {entanglementLeft, 0, 1},
               {entanglementRight, 0, 1},
               {entanglementLeft, 1, 0},
               {entanglementRight, 1, 0},
               {entanglementLeft, 1, 1},
               {entanglementRight, 1, 1}}}),
      ::testing::ElementsAre(::testing::UnorderedElementsAre(
          ::testing::UnorderedElementsAre(0U, 1U, 2U, 3U, 4U, 5U, 6U, 7U))));
}
} // namespace na::zoned
