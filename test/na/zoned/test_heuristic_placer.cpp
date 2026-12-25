/*
 * Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
 * Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
 * All rights reserved.
 *
 * SPDX-License-Identifier: MIT
 *
 * Licensed under the MIT License
 */

#include "na/zoned/layout_synthesizer/placer/HeuristicPlacer.hpp"

#include <cstddef>
#include <gmock/gmock-function-mocker.h>
#include <gmock/gmock-matchers.h>
#include <gtest/gtest.h>
#include <map>
#include <src/gtest-internal-inl.h>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace na::zoned {
constexpr std::string_view configJson = R"({
  "useWindow": true,
  "windowMinWidth": 4,
  "windowRatio": 1.5,
  "windowShare": 0.6,
  "method": "astar",
  "deepeningFactor": 0.6,
  "deepeningValue": 0.2,
  "lookaheadFactor": 0.2,
  "reuseLevel": 5.0
})";
class AStarPlacerPlaceTest : public ::testing::Test {
protected:
  Architecture architecture;
  HeuristicPlacer::Config config;
  HeuristicPlacer placer;
  AStarPlacerPlaceTest()
      : architecture(Architecture::fromFile(TEST_GRID_ARCHITECTURE)),
        config(nlohmann::json::parse(configJson)
                   .template get<HeuristicPlacer::Config>()),
        placer(architecture, config) {}
};
TEST_F(AStarPlacerPlaceTest, Empty) {
  constexpr size_t nQubits = 1;
  EXPECT_THAT(placer.place(architecture.makeInitialPlacement(nQubits), {}, {}),
              ::testing::ElementsAre(::testing::SizeIs(nQubits)));
}
TEST_F(AStarPlacerPlaceTest, OneGate) {
  constexpr size_t nQubits = 2;
  EXPECT_THAT(placer.place(architecture.makeInitialPlacement(nQubits),
                           {{{0U, 1U}}}, {}),
              ::testing::ElementsAre(::testing::SizeIs(nQubits),
                                     ::testing::SizeIs(nQubits),
                                     ::testing::SizeIs(nQubits)));
}
TEST_F(AStarPlacerPlaceTest, TwoGatesCons) {
  constexpr size_t nQubits = 4;
  const auto& placement = placer.place(
      architecture.makeInitialPlacement(nQubits), {{{0U, 1U}, {2U, 3U}}}, {});
  EXPECT_THAT(placement, ::testing::SizeIs(3));
  EXPECT_THAT(placement, ::testing::Each(::testing::SizeIs(nQubits)));
  std::map<size_t, qc::Qubit> qubitsInStorageByX;
  std::unordered_set<size_t> qubitsInStorageYs;
  for (qc::Qubit q = 0; q < placement.front().size(); ++q) {
    const auto& [slm, r, c] = placement.front()[q];
    EXPECT_TRUE(slm.get().isStorage());
    const auto& [x, y] = architecture.exactSLMLocation(slm, r, c);
    qubitsInStorageByX.emplace(x, q);
    qubitsInStorageYs.emplace(y);
  }
  std::vector<qc::Qubit> qubitsInStorageAsc;
  for (const auto& [_, q] : qubitsInStorageByX) {
    qubitsInStorageAsc.push_back(q);
  }
  EXPECT_THAT(qubitsInStorageAsc, ::testing::ElementsAre(0U, 1U, 2U, 3U));
  EXPECT_THAT(qubitsInStorageYs, ::testing::UnorderedElementsAre(19UL * 3));
  std::map<size_t, qc::Qubit> qubitsInEntanglementByX;
  std::unordered_set<size_t> qubitsInEntanglementYs;
  for (qc::Qubit q = 0; q < placement[1].size(); ++q) {
    const auto& [slm, r, c] = placement[1][q];
    EXPECT_TRUE(slm.get().isEntanglement());
    const auto& [x, y] = architecture.exactSLMLocation(slm, r, c);
    qubitsInEntanglementByX.emplace(x, q);
    qubitsInEntanglementYs.emplace(y);
  }
  std::vector<qc::Qubit> qubitsInEntanglementAsc;
  for (const auto& [_, q] : qubitsInEntanglementByX) {
    qubitsInEntanglementAsc.push_back(q);
  }
  EXPECT_THAT(qubitsInEntanglementAsc, ::testing::ElementsAre(0U, 1U, 2U, 3U));
  EXPECT_THAT(qubitsInEntanglementYs, ::testing::UnorderedElementsAre(70UL));
}
TEST_F(AStarPlacerPlaceTest, OneGateCross) {
  constexpr size_t nQubits = 2;
  const auto& placement = placer.place(
      architecture.makeInitialPlacement(nQubits), {{{1U, 0U}}}, {});
  EXPECT_THAT(placement, ::testing::SizeIs(3));
  EXPECT_THAT(placement, ::testing::Each(::testing::SizeIs(nQubits)));
  std::map<size_t, qc::Qubit> qubitsInEntanglementByX;
  for (qc::Qubit q = 0; q < placement[1].size(); ++q) {
    const auto& [slm, r, c] = placement[1][q];
    EXPECT_TRUE(slm.get().isEntanglement());
    const auto x = architecture.exactSLMLocation(slm, r, c).first;
    qubitsInEntanglementByX.emplace(x, q);
  }
  std::vector<qc::Qubit> qubitsInEntanglementAsc;
  for (const auto& [_, q] : qubitsInEntanglementByX) {
    qubitsInEntanglementAsc.push_back(q);
  }
  EXPECT_THAT(qubitsInEntanglementAsc, ::testing::ElementsAre(0U, 1U));
}
TEST_F(AStarPlacerPlaceTest, TwoGatesZip) {
  constexpr size_t nQubits = 4;
  const auto& placement = placer.place(
      architecture.makeInitialPlacement(nQubits), {{{0U, 2U}, {1U, 3U}}}, {});
  EXPECT_THAT(placement, ::testing::SizeIs(3));
  EXPECT_THAT(placement, ::testing::Each(::testing::SizeIs(nQubits)));
  std::map<size_t, qc::Qubit> qubitsInEntanglementByX;
  std::unordered_set<size_t> qubitsInEntanglementYs;
  for (qc::Qubit q = 0; q < placement[1].size(); ++q) {
    const auto& [slm, r, c] = placement[1][q];
    EXPECT_TRUE(slm.get().isEntanglement());
    const auto& [x, y] = architecture.exactSLMLocation(slm, r, c);
    qubitsInEntanglementByX.emplace(x, q);
    qubitsInEntanglementYs.emplace(y);
  }
  std::vector<qc::Qubit> qubitsInEntanglementAsc;
  for (const auto& [_, q] : qubitsInEntanglementByX) {
    qubitsInEntanglementAsc.push_back(q);
  }
  EXPECT_THAT(qubitsInEntanglementAsc,
              ::testing::AnyOf(::testing::ElementsAre(0U, 2U, 1U, 3U),
                               ::testing::ElementsAre(1U, 3U, 0U, 2U)));
  EXPECT_THAT(qubitsInEntanglementYs, ::testing::UnorderedElementsAre(70UL));
}
TEST_F(AStarPlacerPlaceTest, FullEntanglementZone) {
  constexpr size_t nQubits = 32;
  const auto& placement =
      placer.place(architecture.makeInitialPlacement(nQubits),
                   {{{0U, 1U},
                     {2U, 3U},
                     {4U, 5U},
                     {6U, 7U},
                     {8U, 9U},
                     {10U, 11U},
                     {12U, 13U},
                     {14U, 15U},
                     {16U, 17U},
                     {18U, 19U},
                     {20U, 21U},
                     {22U, 23U},
                     {24U, 25U},
                     {26U, 27U},
                     {28U, 29U},
                     {30U, 31U}}},
                   {});
  EXPECT_THAT(placement, ::testing::SizeIs(3));
  EXPECT_THAT(placement, ::testing::Each(::testing::SizeIs(nQubits)));
  std::unordered_set<std::pair<size_t, size_t>> qubitsLocationsInEntanglement;
  for (qc::Qubit q = 0; q < placement[1].size(); ++q) {
    const auto& [slm, r, c] = placement[1][q];
    EXPECT_TRUE(slm.get().isEntanglement());
    const auto& [x, y] = architecture.exactSLMLocation(slm, r, c);
    qubitsLocationsInEntanglement.emplace(x, y);
  }
  EXPECT_THAT(qubitsLocationsInEntanglement, ::testing::SizeIs(nQubits));
}
TEST_F(AStarPlacerPlaceTest, ParallelGatesAcrossRows) {
  const auto initial = architecture.makeInitialPlacement(24);
  const TwoQubitGateLayer gates{{0, 23}, {1, 22}, {2, 21}, {3, 20}};
  for (const auto method : {HeuristicPlacer::Config::Method::ASTAR,
                            HeuristicPlacer::Config::Method::IDS}) {
    HeuristicPlacer candidate(architecture,
                              HeuristicPlacer::Config::createForMethod(method));
    const auto layers = candidate.place(initial, {gates}, {});
    ASSERT_EQ(layers.size(), 3);
    for (const auto& layer : layers) {
      EXPECT_EQ(SiteSet(layer.begin(), layer.end()).size(), initial.size());
    }
    for (const auto& [a, b] : gates) {
      const auto& [slm, row, col] = layers[1][a];
      ASSERT_TRUE(slm.get().isEntanglement());
      EXPECT_EQ(layers[1][b],
                architecture.otherEntanglementSite(slm, row, col));
    }
  }
}

TEST_F(AStarPlacerPlaceTest, TwoTwoQubitLayerReuse) {
  constexpr size_t nQubits = 3;
  const auto& placement =
      placer.place(architecture.makeInitialPlacement(nQubits),
                   {{{0U, 1U}}, {{1U, 2U}}}, {{1U}});
  EXPECT_THAT(placement, ::testing::SizeIs(5));
  EXPECT_THAT(placement, ::testing::Each(::testing::SizeIs(nQubits)));
  // Check that qubit 1 remains in the entanglement zone while qubits 0 and 2
  // are placed in the storage zone in the intermediate layer
  EXPECT_TRUE(std::get<0>(placement[2][0]).get().isStorage());
  EXPECT_TRUE(std::get<0>(placement[2][1]).get().isEntanglement());
  EXPECT_TRUE(std::get<0>(placement[2][2]).get().isStorage());
  // Check that qubit 1 remains at the same position from layer 1 through 3
  EXPECT_EQ(std::get<0>(placement[1][1]).get(),
            std::get<0>(placement[2][1]).get());
  EXPECT_EQ(std::get<1>(placement[1][1]), std::get<1>(placement[2][1]));
  EXPECT_EQ(std::get<2>(placement[1][1]), std::get<2>(placement[2][1]));
  EXPECT_EQ(std::get<0>(placement[2][1]).get(),
            std::get<0>(placement[3][1]).get());
  EXPECT_EQ(std::get<1>(placement[2][1]), std::get<1>(placement[3][1]));
  EXPECT_EQ(std::get<2>(placement[2][1]), std::get<2>(placement[3][1]));
}
TEST(HeuristicPlacerTest, NoSolution) {
  Architecture architecture(Architecture::fromFile(TEST_GRID_ARCHITECTURE));
  HeuristicPlacer::Config config = R"({
  "useWindow": true,
  "windowMinWidth": 0,
  "windowRatio": 1.0,
  "windowShare": 0.0,
  "method": "astar",
  "deepeningFactor": 0.6,
  "deepeningValue": 0.2,
  "lookaheadFactor": 0.2,
  "reuseLevel": 5.0
})"_json;
  HeuristicPlacer placer(architecture, config);
  constexpr size_t nQubits = 2;
  EXPECT_THROW(std::ignore =
                   placer.place(architecture.makeInitialPlacement(nQubits),
                                {{{0U, 1U}}}, {}),
               std::runtime_error);
}
TEST(HeuristicPlacerTest, QueuedNodeLimit) {
  Architecture architecture(Architecture::fromFile(TEST_GRID_ARCHITECTURE));
  HeuristicPlacer placer(architecture, R"({
  "useWindow": true,
  "windowMinWidth": 4,
  "windowRatio": 1.5,
  "windowShare": 0.6,
  "method": "astar",
  "deepeningFactor": 0.6,
  "deepeningValue": 0.2,
  "lookaheadFactor": 0.2,
  "reuseLevel": 5.0,
  "maxNodes": 2
})"_json);
  constexpr size_t nQubits = 8;
  EXPECT_THAT(
      [&] {
        std::ignore =
            placer.place(architecture.makeInitialPlacement(nQubits),
                         {{{0U, 1U}, {2U, 3U}, {4U, 5U}, {6U, 7U}}}, {});
      },
      ::testing::ThrowsMessage<std::runtime_error>(
          ::testing::HasSubstr("queued nodes")));
}
TEST_F(AStarPlacerPlaceTest, InvalidWindowRatio) {
  config.windowRatio = 0;
  EXPECT_THROW(HeuristicPlacer(architecture, config), std::invalid_argument);
}
TEST_F(AStarPlacerPlaceTest, WindowExpansion) {
  config.windowMinWidth = 1;
  config.windowRatio = 1.0;
  // A target of 18 options exceeds the 16 available gate sites.
  for (const auto share : {1.0, 9.0}) {
    config.windowShare = share;
    HeuristicPlacer windowPlacer(architecture, config);
    const auto placement = windowPlacer.place(
        architecture.makeInitialPlacement(4), {{{0U, 3U}, {1U, 2U}}}, {});
    ASSERT_EQ(placement.size(), 3U);
    const auto& gates = placement[1];
    EXPECT_EQ(SiteSet(gates.begin(), gates.end()).size(), 4U);
  }

  // Five of six atoms must return to storage. Only four vacancies are
  // near the three pairs. The fifth is on the opposite side of the array.
  auto initial = architecture.makeInitialPlacement(399);
  initial.erase(initial.begin(), initial.begin() + 4);
  const auto& pair = *architecture.entanglementZones.front();
  for (size_t row = 0; row < 3; ++row) {
    initial.emplace_back(pair.front(), row, 0);
    initial.emplace_back(pair.back(), row, 0);
  }
  HeuristicPlacer defaults(architecture, {});
  const auto result = defaults.place(
      std::move(initial), {{{395, 396}, {397, 398}, {399, 400}}}, {});
  const auto& final = result.back();
  EXPECT_EQ(SiteSet(final.begin(), final.end()).size(), 401U);
  EXPECT_THAT(final, ::testing::Contains(
                         Site{*architecture.storageZones.front(), 0, 19}));
}
TEST(HeuristicPlacerTest, PlacementForTwoStorageSLMs) {
  const auto architecture = Architecture::fromJSON(R"({
  "version": 1,
  "name": "a_star_placer_architecture",
  "storage": [
    {"id": 0, "origin": [0, 0], "rows": 2, "columns": 20, "spacing": [3, 3]},
    {"id": 1, "origin": [0, 6], "rows": 18, "columns": 20, "spacing": [3, 3]}
  ],
  "array_pairs": [
    {"id": 0, "arrays": [
      {"id": 3, "origin": [5, 70], "rows": 4, "columns": 4, "spacing": [12, 10]},
      {"id": 2, "origin": [7, 70], "rows": 4, "columns": 4, "spacing": [12, 10]}
    ]}
  ],
  "zones": [
    {"id": "zone_cz0", "role": "cz", "from": [5, 70], "to": [55, 110]}
  ],
  "aods": [{"id": 0, "rows": 20, "columns": 20, "spacing": 2}],
  "movement": {"max_speed": 30},
  "time": {"load": 1, "store": 1, "ry": 1, "rz": 1, "cz": 1, "unit": "us"},
  "distance": {"interaction": 10, "unit": "um"}
})"_json);
  auto config =
      nlohmann::json::parse(configJson).get<HeuristicPlacer::Config>();
  config.useWindow = false;
  HeuristicPlacer placer(architecture, config);
  constexpr size_t nQubits = 50;
  const auto placement = placer.place(
      architecture.makeInitialPlacement(nQubits), {{{0U, 49U}}}, {});
  ASSERT_THAT(placement, ::testing::SizeIs(3));
  EXPECT_THAT(placement, ::testing::Each(::testing::SizeIs(nQubits)));
  EXPECT_THAT(placement.front(), ::testing::Contains(::testing::FieldsAre(
                                     ::testing::Field(&SLM::id, 1U),
                                     ::testing::Lt(18), ::testing::Lt(20))));
  const auto& storage = placement.back();
  EXPECT_EQ(SiteSet(storage.begin(), storage.end()).size(), nQubits);
  EXPECT_TRUE(std::get<0>(storage[0]).get().isStorage());
  EXPECT_TRUE(std::get<0>(storage[49]).get().isStorage());

  // Fill the nearest array. Only the two atoms on the other array move.
  // Expanding all 40 return sites would exhaust the A* queue.
  config.useWindow = true;
  config.maxNodes = 32;
  HeuristicPlacer bounded(architecture, config);
  auto full = architecture.makeInitialPlacement(400);
  full.erase(full.begin() + 2, full.begin() + 40);
  const auto result = bounded.place(std::move(full), {{{0U, 1U}}}, {});
  const auto& returned = result.back();
  EXPECT_EQ(SiteSet(returned.begin(), returned.end()).size(), 362U);
  for (const auto q : {0U, 1U}) {
    EXPECT_EQ(std::get<0>(returned[q]).get().id, 0U);
  }
}
TEST_F(AStarPlacerPlaceTest, NearestFreeStorageColumn) {
  const auto& slm = *architecture.storageZones.front();
  SiteSet occupied;
  for (size_t c = 0; c < slm.nCols; ++c) {
    if (c != 2 && c != 8 && c != 10) {
      for (size_t r = 0; r < slm.nRows; ++r) {
        occupied.emplace(slm, r, c);
      }
    }
  }
  const auto indices = placer.discretizeNonOccupiedStorageSites(occupied);
  const auto& nearest = indices.second.at(slm).nearest;
  EXPECT_EQ(nearest.at(0), 0);
  EXPECT_EQ(nearest.at(5), 0); // Halfway between columns 2 and 8.
  EXPECT_EQ(nearest.at(6), 1);
  EXPECT_EQ(nearest.at(8), 1);
  EXPECT_EQ(nearest.back(), 2);
}

TEST(HeuristicPlacerTest, AStarSearch) {
  // for testing purposes, we do not use the structure of nodes and just use
  // their respective address to identify a location in a 4x4 grid that looks
  // like the following, where the cost of each edge is 1:
  // ┌Start┐        ┌─────┐        ┌─────┐        ┌─────┐
  // │  0  ├─────→  │  1  ├─────→  │  2  ├─────→  │  3  │
  // └─────┘        └──┬──┘        └──┬──┘        └──┬──┘
  //    │              │              │              │
  //    ↓              ↓              ↓              ↓
  // ┌─────┐        ┌─────┐        ┌─────┐        ┌─────┐
  // │  4  ├─────→  │  5  ├─────→  │  6  ├─────→  │  7  │
  // └──┬──┘        └──┬──┘        └──┬──┘        └──┬──┘
  //    │              │              │              │
  //    ↓              ↓              ↓              ↓
  // ┌─────┐        ┌─────┐        ┌─────┐        ┌─────┐
  // │  8  ├─────→  │  9  ├─────→  │  10 ├─────→  │  11 │
  // └──┬──┘        └──┬──┘        └──┬──┘        └──┬──┘
  //    │              │              │              │
  //    ↓              ↓              ↓              ↓
  // ┌─────┐        ┌─────┐        ┌Goal=┐        ┌─────┐
  // │  12 ├─────→  │  13 ├─────→  │  14 ├─────→  │  15 │
  // └─────┘        └─────┘        └=====┘        └─────┘
  struct Node {
    double distanceToGoal = 0;
    std::vector<std::shared_ptr<const Node>> neighbors{};
    explicit Node(const double d) : distanceToGoal(d) {}
  };
  const std::vector nodes{
      std::make_shared<Node>(std::hypot(2, 3)),
      std::make_shared<Node>(std::hypot(1, 3)),
      std::make_shared<Node>(std::hypot(0, 3)),
      std::make_shared<Node>(std::hypot(1, 3)),
      std::make_shared<Node>(std::hypot(2, 2)),
      std::make_shared<Node>(std::hypot(1, 2)),
      std::make_shared<Node>(std::hypot(0, 2)),
      std::make_shared<Node>(std::hypot(1, 2)),
      std::make_shared<Node>(std::hypot(2, 1)),
      std::make_shared<Node>(std::hypot(1, 1)),
      std::make_shared<Node>(std::hypot(0, 1)),
      std::make_shared<Node>(std::hypot(1, 1)),
      std::make_shared<Node>(std::hypot(2, 0)),
      std::make_shared<Node>(std::hypot(1, 0)),
      std::make_shared<Node>(std::hypot(0, 0)),
      std::make_shared<Node>(std::hypot(1, 0)),
  };
  nodes[0]->neighbors = {nodes[1], nodes[4]};
  nodes[1]->neighbors = {nodes[2], nodes[5]};
  nodes[2]->neighbors = {nodes[3], nodes[6]};
  nodes[3]->neighbors = {nodes[7]};
  nodes[4]->neighbors = {nodes[5], nodes[8]};
  nodes[5]->neighbors = {nodes[6], nodes[9]};
  nodes[6]->neighbors = {nodes[7], nodes[10]};
  nodes[7]->neighbors = {nodes[11]};
  nodes[8]->neighbors = {nodes[9], nodes[12]};
  nodes[9]->neighbors = {nodes[10], nodes[13]};
  nodes[10]->neighbors = {nodes[11], nodes[14]};
  nodes[11]->neighbors = {nodes[15]};
  nodes[12]->neighbors = {nodes[13]};
  nodes[13]->neighbors = {nodes[14]};
  nodes[14]->neighbors = {nodes[15]};
  const auto goal = HeuristicPlacer::aStarTreeSearch<Node>(
      /* start: */
      nodes[0],
      /* getNeighbors: */
      [](std::shared_ptr<const Node> node)
          -> std::vector<std::shared_ptr<const Node>> {
        return node->neighbors;
      },
      /* isGoal: */
      [&nodes](const Node& node) -> bool { return &node == nodes[14].get(); },
      /* getCost: */
      [](const Node& /* unused */) -> double { return 1.0; },
      /* getHeuristic: */
      [](const Node& node) -> double { return node.distanceToGoal; },
      1'000'000);
  EXPECT_EQ(goal, nodes[14]);
}
} // namespace na::zoned
