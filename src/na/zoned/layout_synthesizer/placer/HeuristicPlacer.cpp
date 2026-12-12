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

#include "PlacementWindow.hpp"
#include "ir/Definitions.hpp"
#include "na/zoned/Architecture.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <numeric>
#include <optional>
#include <ranges>
#include <spdlog/spdlog.h>
#include <stdexcept>
#include <tuple>
#include <type_traits>
#include <unordered_set>
#include <utility>
#include <vector>

namespace na::zoned {
namespace {
/// Lines on different arrays share an index if their coordinates coincide.
auto lineIndices(const auto& coordinates) -> RowColumnMap<size_t> {
  RowColumnMap<size_t> indices;
  indices.reserve(coordinates.size());
  size_t index = 0;
  for (const auto& lines : coordinates | std::views::values) {
    for (const auto& line : lines) {
      indices.emplace(line, index);
    }
    ++index;
  }
  return indices;
}
} // namespace

auto HeuristicPlacer::discretizePlacementOfAtoms(
    const Placement& placement, const std::vector<qc::Qubit>& atoms) const
    -> std::pair<RowColumnMap<size_t>, RowColumnMap<size_t>> {
  std::map<size_t, RowColumnSet> rows;
  std::map<size_t, RowColumnSet> columns;
  for (const auto atom : atoms) {
    const auto& [slm, r, c] = placement[atom];
    const auto& [x, y] = architecture_.get().exactSLMLocation(slm, r, c);
    rows.try_emplace(y).first->second.emplace(std::cref(slm), r);
    columns.try_emplace(x).first->second.emplace(std::cref(slm), c);
  }
  return {lineIndices(rows), lineIndices(columns)};
}

auto HeuristicPlacer::discretizeNonOccupiedStorageSites(
    const SiteSet& occupiedSites) const
    -> std::pair<RowColumnMap<size_t>, SLMMap<StorageColumns>> {
  using Lines =
      std::vector<std::pair<std::reference_wrapper<const SLM>, size_t>>;
  std::map<size_t, Lines> rows;
  std::map<size_t, Lines> columns;
  SLMMap<StorageColumns> columnIndices;
  for (const auto& slm : architecture_.get().storageZones) {
    columnIndices[*slm].nearest.reserve(slm->nCols);
    // find rows with free sites
    for (size_t r = 0; r < slm->nRows; ++r) {
      for (size_t c = 0; c < slm->nCols; ++c) {
        if (!occupiedSites.contains(std::tie(*slm, r, c))) {
          // free site in row r found at column c
          rows[slm->location.second + slm->siteSeparation.second * r]
              .emplace_back(*slm, r);
          break;
        }
      }
    }
    // find columns with free sites
    for (size_t c = 0; c < slm->nCols; ++c) {
      for (size_t r = 0; r < slm->nRows; ++r) {
        if (!occupiedSites.contains(std::tie(*slm, r, c))) {
          // free site in column c found at row r
          columns[slm->location.first + slm->siteSeparation.first * c]
              .emplace_back(*slm, c);
          break;
        }
      }
    }
  }
  size_t columnIndex = 0;
  for (const auto& lines : columns | std::views::values) {
    for (const auto& [slm, column] : lines) {
      columnIndices.at(slm).add(column, columnIndex);
    }
    ++columnIndex;
  }
  for (auto& [slm, indices] : columnIndices) {
    const auto last =
        indices.nearest.empty() ? size_t{0} : indices.nearest.back();
    indices.nearest.resize(slm.get().nCols, last);
  }
  return {lineIndices(rows), std::move(columnIndices)};
}

void HeuristicPlacer::StorageColumns::add(const size_t column,
                                          const size_t index) {
  if (!nearest.empty()) {
    // The lower free column wins ties at the midpoint of a gap.
    nearest.resize(std::midpoint(nearest.size() - 1, column) + 1,
                   nearest.back());
  }
  nearest.resize(column + 1, index);
}

auto HeuristicPlacer::discretizeNonOccupiedEntanglementSites(
    const SiteSet& occupiedSites) const
    -> std::pair<RowColumnMap<size_t>, RowColumnMap<size_t>> {
  std::map<size_t, RowColumnSet> rows;
  std::map<size_t, RowColumnSet> columns;
  for (const auto& zone : architecture_.get().entanglementZones) {
    for (const auto& slm : *zone) {
      // find rows with free sites
      for (size_t r = 0; r < slm.nRows; ++r) {
        for (size_t c = 0; c < slm.nCols; ++c) {
          if (!occupiedSites.contains(std::tie(slm, r, c))) {
            // free site in row r found at column c
            rows.try_emplace(slm.location.second +
                             (slm.siteSeparation.second * r))
                .first->second.emplace(std::cref(slm), r);
            break;
          }
        }
      }
      // find columns with free sites
      for (size_t c = 0; c < slm.nCols; ++c) {
        for (size_t r = 0; r < slm.nRows; ++r) {
          if (!occupiedSites.contains(std::tie(slm, r, c))) {
            // free site in column c found at row r
            columns
                .try_emplace(slm.location.first +
                             (slm.siteSeparation.first * c))
                .first->second.emplace(std::cref(slm), c);
            break;
          }
        }
      }
    }
  }
  return {lineIndices(rows), lineIndices(columns)};
}

auto HeuristicPlacer::placeGatesInEntanglementZone(
    const Placement& previousPlacement,
    const std::unordered_set<qc::Qubit>& reuseQubits,
    const TwoQubitGateLayer& twoQubitGates,
    const std::unordered_set<qc::Qubit>& nextReuseQubits,
    const TwoQubitGateLayer& nextTwoQubitGates) -> Placement {
  auto currentPlacement = previousPlacement;
  //===------------------------------------------------------------------===//
  // Find gates and atoms that must be placed
  //===------------------------------------------------------------------===//
  const auto& arch = architecture_.get();
  // Choose the orientation with the shorter total travel distance. Keep
  // distances in qubit order when the two targets swap.
  const auto assignGate = [&](const QubitPair& gate, const Site& target) {
    const auto& [slm, row, col] = target;
    const auto other = arch.otherEntanglementSite(slm, row, col);
    const auto distance = [&](qc::Qubit q, const Site& site) {
      const auto& [from, r, c] = previousPlacement[q];
      const auto& [to, tr, tc] = site;
      return arch.distance(from, r, c, to, tr, tc);
    };
    const auto left = distance(gate[0], target);
    const auto right = distance(gate[1], other);
    const auto flippedLeft = distance(gate[0], other);
    const auto flippedRight = distance(gate[1], target);
    if (left + right <= flippedLeft + flippedRight) {
      return std::pair{std::array{target, other}, std::array{left, right}};
    }
    return std::pair{std::array{other, target},
                     std::array{flippedLeft, flippedRight}};
  };
  std::vector<std::pair<double, QubitPair>> gatesToPlace;
  gatesToPlace.reserve(twoQubitGates.size());
  std::vector<qc::Qubit> atomsToPlace;
  atomsToPlace.reserve(2 * twoQubitGates.size());
  for (const auto& gate : twoQubitGates) {
    const auto& [first, second] = gate;
    if (const auto firstQubitReuse =
            reuseQubits.contains(first) &&
            std::get<0>(previousPlacement[first]).get().isEntanglement();
        !firstQubitReuse &&
        (!reuseQubits.contains(second) ||
         std::get<0>(previousPlacement[second]).get().isStorage())) {
      const auto& [storageSLM1, storageRow1, storageCol1] =
          previousPlacement[first];
      const auto& [storageSLM2, storageRow2, storageCol2] =
          previousPlacement[second];
      const auto& nearest =
          arch.nearestEntanglementSite(storageSLM1, storageRow1, storageCol1,
                                       storageSLM2, storageRow2, storageCol2);
      gatesToPlace.emplace_back(
          std::ranges::max(assignGate(gate, nearest).second), gate);
      atomsToPlace.emplace_back(first);
      atomsToPlace.emplace_back(second);
    } else {
      // one of the qubits is reused, so no need to place a gate
      if (firstQubitReuse) {
        const auto& [slm, r, c] = previousPlacement[first];
        currentPlacement[second] = arch.otherEntanglementSite(slm, r, c);
      } else {
        // the second qubit is reused
        const auto& [slm, r, c] = previousPlacement[second];
        currentPlacement[first] = arch.otherEntanglementSite(slm, r, c);
      }
    }
  }
  if (gatesToPlace.empty()) {
    return currentPlacement;
  }
  //===------------------------------------------------------------------===//
  // Discretize the previous placement of the atoms to be placed
  //===------------------------------------------------------------------===//
  const auto& [discreteRows, discreteColumns] =
      discretizePlacementOfAtoms(previousPlacement, atomsToPlace);
  //===------------------------------------------------------------------===//
  // Extract occupied entanglement sites from the previous placement
  //===------------------------------------------------------------------===//
  // Reusing an atom reserves both sites of its entanglement pair.
  SiteSet occupiedEntanglementSites{};
  for (const auto qubit : reuseQubits) {
    const auto& [slm, r, c] = previousPlacement[qubit];
    if (slm.get().isEntanglement()) {
      occupiedEntanglementSites.emplace(slm, r, c);
      // also add the interaction partner's site to the set
      const auto& [otherSLM, otherRow, otherCol] =
          arch.otherEntanglementSite(slm, r, c);
      occupiedEntanglementSites.emplace(otherSLM, otherRow, otherCol);
    }
  }
  //===------------------------------------------------------------------===//
  // Discretize the free sites for the atoms to be placed
  //===------------------------------------------------------------------===//
  const auto& [discreteTargetRows, discreteTargetColumns] =
      discretizeNonOccupiedEntanglementSites(occupiedEntanglementSites);
  const auto discreteTarget = [&](const Site& target) {
    const auto& [slm, row, col] = target;
    return DiscreteSite{discreteTargetRows.at({slm, row}),
                        discreteTargetColumns.at({slm, col})};
  };
  std::ranges::sort(gatesToPlace, std::greater<>{});
  const size_t nJobs = gatesToPlace.size();
  std::vector<GateJob> gateJobs;
  gateJobs.reserve(nJobs);
  for (const auto& gate : gatesToPlace | std::views::values) {
    const auto& [leftAtom, rightAtom] = gate;
    const auto& [leftSLM, leftRow, leftCol] = previousPlacement[leftAtom];
    const auto& [rightSLM, rightRow, rightCol] = previousPlacement[rightAtom];
    const auto& nearest = arch.nearestEntanglementSite(
        leftSLM, leftRow, leftCol, rightSLM, rightRow, rightCol);
    auto& job = gateJobs.emplace_back();
    job.qubits = gate;
    job.currentSites = std::array{
        std::array{discreteRows.at(std::pair{std::cref(leftSLM), leftRow}),
                   discreteColumns.at(std::pair{std::cref(leftSLM), leftCol})},
        std::array{
            discreteRows.at(std::pair{std::cref(rightSLM), rightRow}),
            discreteColumns.at(std::pair{std::cref(rightSLM), rightCol})}};
    const PlacementWindow window{config_.windowMinWidth, config_.windowRatio,
                                 config_.windowShare, config_.useWindow};
    window.visit(
        arch, nearest, occupiedEntanglementSites, nJobs, [&](const Site& site) {
          const auto [targets, distances] = assignGate(gate, site);
          job.options.push_back(
              {targets[0],
               {discreteTarget(targets[0]), discreteTarget(targets[1])},
               {static_cast<float>(distances[0]),
                static_cast<float>(distances[1])}});
        });
    if (job.options.empty()) {
      throw std::runtime_error(
          "No free entanglement pair in the placement window.");
    }
    std::ranges::sort(job.options, {}, &GateJob::Option::distance);
    // Reusing an atom fixes its location for the next gate as well.
    const bool leftReuse = nextReuseQubits.contains(leftAtom);
    if (!leftReuse && !nextReuseQubits.contains(rightAtom)) {
      continue;
    }
    const auto reused = leftReuse ? leftAtom : rightAtom;
    for (const auto& [left, right] : nextTwoQubitGates) {
      if (left != reused && right != reused) {
        continue;
      }
      const auto& [nextSLM, nextRow, nextCol] =
          previousPlacement[left == reused ? right : left];
      for (auto& option : job.options) {
        const auto& [slm, row, col] = option.firstTarget;
        const auto& [targetSLM, targetRow, targetCol] =
            leftReuse ? option.firstTarget
                      : arch.otherEntanglementSite(slm, row, col);
        const auto distance = static_cast<float>(arch.distance(
            nextSLM, nextRow, nextCol, targetSLM, targetRow, targetCol));
        option.lookaheadCost = config_.lookaheadFactor * std::sqrt(distance);
        job.meanLookaheadCost += option.lookaheadCost;
      }
      job.meanLookaheadCost /= static_cast<float>(job.options.size());
      break;
    }
  }
  //===------------------------------------------------------------------===//
  // Get the extent of discrete source and target
  //===------------------------------------------------------------------===//
  const auto maxDiscreteSourceRow =
      std::ranges::max(discreteRows | std::views::values);
  const auto maxDiscreteSourceColumn =
      std::ranges::max(discreteColumns | std::views::values);
  const auto maxDiscreteTargetRow =
      std::ranges::max(discreteTargetRows | std::views::values);
  const auto maxDiscreteTargetColumn =
      std::ranges::max(discreteTargetColumns | std::views::values);
  const std::array<float, 2> scaleFactors{
      std::min(1.F, static_cast<float>(1 + maxDiscreteTargetRow) /
                        static_cast<float>(1 + maxDiscreteSourceRow)),
      std::min(1.F, static_cast<float>(1 + maxDiscreteTargetColumn) /
                        static_cast<float>(1 + maxDiscreteSourceColumn))};
  //===------------------------------------------------------------------===//
  // Search for a placement
  //===------------------------------------------------------------------===//
  auto node = search(gateJobs, scaleFactors);
  //===------------------------------------------------------------------===//
  // Extract the final mapping
  //===------------------------------------------------------------------===//
  while (node->parent != nullptr) {
    assert(0 < node->level);
    assert(node->level <= gateJobs.size());
    const auto& job = gateJobs[node->level - 1];
    const auto& option = job.options[node->option];
    const auto& [slm, row, col] = option.firstTarget;
    currentPlacement[job.qubits[0]] = option.firstTarget;
    currentPlacement[job.qubits[1]] = arch.otherEntanglementSite(slm, row, col);
    node = node->parent;
  }
  return currentPlacement;
}

auto HeuristicPlacer::placeAtomsInStorageZone(
    const Placement& previousPlacement,
    const std::unordered_set<qc::Qubit>& reuseQubits,
    const TwoQubitGateLayer& twoQubitGates,
    const TwoQubitGateLayer& nextTwoQubitGates) -> Placement {
  auto currentPlacement = previousPlacement;
  if (twoQubitGates.empty()) {
    return currentPlacement;
  }
  //===------------------------------------------------------------------===//
  // Find atoms that must be placed
  //===------------------------------------------------------------------===//
  std::vector<qc::Qubit> atomsToPlace;
  atomsToPlace.reserve(2 * twoQubitGates.size());
  const auto& arch = architecture_.get();
  double maxDistance = 0.0;
  size_t atomIndexWithMaxDistance = 0;
  for (const auto& gate : twoQubitGates) {
    for (const auto qubit : gate) {
      const auto& [slm, r, c] = previousPlacement[qubit];
      const auto& [nearestSLM, nearestRow, nearestCol] =
          architecture_.get().nearestStorageSite(slm, r, c);
      const auto distance = architecture_.get().distance(
          slm, r, c, nearestSLM, nearestRow, nearestCol);
      if (distance > maxDistance) {
        maxDistance = distance;
        atomIndexWithMaxDistance = atomsToPlace.size();
      }
      atomsToPlace.emplace_back(qubit);
    }
  }
  //===------------------------------------------------------------------===//
  // Discretize the previous placement of the atoms to be placed
  //===------------------------------------------------------------------===//
  // Start with the farthest atom and order the others by distance to it.
  std::swap(atomsToPlace.front(), atomsToPlace[atomIndexWithMaxDistance]);
  const auto& [firstSLM, firstRow, firstCol] =
      previousPlacement[atomsToPlace.front()];
  std::vector<std::pair<double, qc::Qubit>> distances;
  distances.reserve(atomsToPlace.size() - 1);
  for (const auto atom : atomsToPlace | std::views::drop(1)) {
    const auto& [slm, r, c] = previousPlacement[atom];
    distances.emplace_back(
        architecture_.get().distance(slm, r, c, firstSLM, firstRow, firstCol),
        atom);
  }
  std::ranges::sort(distances);
  std::ranges::copy(distances | std::views::values, atomsToPlace.begin() + 1);
  const auto& [discreteRows, discreteColumns] =
      discretizePlacementOfAtoms(previousPlacement, atomsToPlace);
  //===------------------------------------------------------------------===//
  // Extract occupied storage sites from the previous placement
  //===------------------------------------------------------------------===//
  SiteSet occupiedStorageSites{};
  for (const auto& [slm, r, c] : previousPlacement) {
    if (slm.get().isStorage()) {
      occupiedStorageSites.emplace(slm, r, c);
    }
  }
  //===------------------------------------------------------------------===//
  // Discretize the free sites for the atoms to be placed
  //===------------------------------------------------------------------===//
  const auto& [discreteTargetRows, columnsBySLM] =
      discretizeNonOccupiedStorageSites(occupiedStorageSites);
  size_t maxDiscreteTargetColumn = 0;
  for (const auto& columns : columnsBySLM | std::views::values) {
    maxDiscreteTargetColumn =
        std::max(maxDiscreteTargetColumn, columns.nearest.back());
  }

  const size_t nJobs = atomsToPlace.size();
  std::vector<AtomJob> atomJobs;
  atomJobs.reserve(nJobs);
  size_t minDiscreteColumnOfNearestSite = std::numeric_limits<size_t>::max();
  size_t maxDiscreteColumnOfNearestSite = 0;
  for (const auto atom : atomsToPlace) {
    const auto& [previousSLM, previousRow, previousCol] =
        previousPlacement[atom];
    const auto& nearest = architecture_.get().nearestStorageSite(
        previousSLM, previousRow, previousCol);
    const auto& [nearestSLM, nearestRow, nearestCol] = nearest;
    const auto& columnIndices = columnsBySLM.at(nearestSLM).nearest;
    const auto discreteColumnOfNearestSite = columnIndices.at(nearestCol);
    minDiscreteColumnOfNearestSite =
        std::min(minDiscreteColumnOfNearestSite, discreteColumnOfNearestSite);
    maxDiscreteColumnOfNearestSite =
        std::max(maxDiscreteColumnOfNearestSite, discreteColumnOfNearestSite);
    auto& job = atomJobs.emplace_back();
    job.atom = atom;
    job.currentSite = std::array{
        discreteRows.at(std::pair{std::cref(previousSLM), previousRow}),
        discreteColumns.at(std::pair{std::cref(previousSLM), previousCol})};
    if (reuseQubits.contains(atom)) {
      job.options.push_back({previousPlacement[atom], {}, 0.0F});
    }
    const PlacementWindow window{config_.windowMinWidth, config_.windowRatio,
                                 config_.windowShare, config_.useWindow};
    window.visit(
        arch, nearest, occupiedStorageSites, nJobs, [&](const Site& site) {
          const auto& [slm, r, c] = site;
          const auto distance =
              arch.distance(previousSLM, previousRow, previousCol, slm, r, c);
          job.options.push_back({site,
                                 {discreteTargetRows.at({slm, r}),
                                  columnsBySLM.at(slm).nearest[c]},
                                 static_cast<float>(distance)});
        });
    if (job.options.empty()) {
      throw std::runtime_error("No free storage site in the placement window.");
    }
    std::ranges::sort(job.options, {}, &AtomJob::Option::distance);
    for (const auto& [left, right] : nextTwoQubitGates) {
      if (left != atom && right != atom) {
        continue;
      }
      const auto& [nextSLM, nextRow, nextCol] =
          previousPlacement[left == atom ? right : left];
      for (auto& option : job.options) {
        const auto& [slm, r, c] = option.target;
        const auto distance = static_cast<float>(
            architecture_.get().distance(nextSLM, nextRow, nextCol, slm, r, c));
        option.lookaheadCost =
            slm.get().isEntanglement()
                ? std::max(0.0F, std::sqrt(distance) - config_.reuseLevel)
                : config_.lookaheadFactor * std::sqrt(distance);
        job.meanLookaheadCost += option.lookaheadCost;
      }
      job.meanLookaheadCost /= static_cast<float>(job.options.size());
      break;
    }
  }
  //===------------------------------------------------------------------===//
  // Get the extent of discrete source and target
  //===------------------------------------------------------------------===//
  const auto maxDiscreteSourceRow =
      std::ranges::max(discreteRows | std::views::values);
  const auto maxDiscreteSourceColumn =
      std::ranges::max(discreteColumns | std::views::values);
  const auto maxDiscreteTargetRow =
      std::ranges::max(discreteTargetRows | std::views::values);
  const std::array<float, 2> scaleFactors{
      std::min(1.F, static_cast<float>(1 + maxDiscreteTargetRow) /
                        static_cast<float>(1 + maxDiscreteSourceRow)),
      std::min(
          std::max(1.F, static_cast<float>(maxDiscreteColumnOfNearestSite -
                                           minDiscreteColumnOfNearestSite) /
                            static_cast<float>(maxDiscreteSourceColumn)),
          static_cast<float>(1 + maxDiscreteTargetColumn) /
              static_cast<float>(1 + maxDiscreteSourceColumn))};
  //===------------------------------------------------------------------===//
  // Search for a placement
  //===------------------------------------------------------------------===//
  auto node = search(atomJobs, scaleFactors);
  //===------------------------------------------------------------------===//
  // Extract the final mapping
  //===------------------------------------------------------------------===//
  while (node->parent != nullptr) {
    assert(0 < node->level);
    assert(node->level <= atomJobs.size());
    const auto& job = atomJobs[node->level - 1];
    assert(node->option < job.options.size());
    currentPlacement[job.atom] = job.options[node->option].target;
    node = node->parent;
  }
  return currentPlacement;
}

template <class Job>
auto HeuristicPlacer::search(const std::vector<Job>& jobs,
                             const std::array<float, 2>& scaleFactors) const
    -> std::shared_ptr<const SearchNode> {
  const auto neighbors = [&jobs](const auto& node) {
    return getNeighbors(jobs, node);
  };
  const auto goal = [&jobs](const SearchNode& node) {
    return node.level == jobs.size();
  };
  const auto heuristic = [&](const SearchNode& node) {
    return getHeuristic(jobs, scaleFactors, node);
  };
  auto start = std::make_shared<const SearchNode>();
  switch (config_.method) {
  case Config::Method::IDS:
    return iterativeDivingSearch<SearchNode>(std::move(start), neighbors, goal,
                                             getCost, heuristic, config_.trials,
                                             config_.queueCapacity);
  case Config::Method::ASTAR:
    return aStarTreeSearch<SearchNode>(std::move(start), neighbors, goal,
                                       getCost, heuristic, config_.maxNodes);
  }
  qc::unreachable();
}

auto HeuristicPlacer::getCost(const SearchNode& node) -> float {
  float cost = node.lookaheadCost;
  for (const auto d : node.maxDistancesOfPlacedAtomsPerGroup) {
    cost += std::sqrt(d);
  }
  return cost;
}

auto HeuristicPlacer::sumStdDeviationForGroups(
    const std::array<float, 2>& scaleFactors,
    const std::vector<CompatibilityGroup>& groups) -> float {
  float sumStdDev = 0.F;
  for (const auto& groupPair : groups) {
    for (size_t i = 0; i < 2; ++i) {
      const auto& group = groupPair[i];
      std::vector<float> diffs;
      diffs.reserve(group.size());
      for (const auto& [key, value] : group) {
        diffs.emplace_back(static_cast<float>(value) -
                           (scaleFactors[i] * static_cast<float>(key)));
      }
      const auto n = static_cast<float>(group.size());
      const auto mean = std::accumulate(diffs.cbegin(), diffs.cend(), 0.F) / n;
      const auto variance =
          std::accumulate(diffs.cbegin(), diffs.cend(), 0.F,
                          [mean](const float acc, const float diff) -> float {
                            return acc + ((diff - mean) * (diff - mean));
                          }) /
          n;
      sumStdDev += std::sqrt(variance);
    }
  }
  return sumStdDev;
}

template <class Job>
auto HeuristicPlacer::getHeuristic(const std::vector<Job>& jobs,
                                   const std::array<float, 2>& scaleFactors,
                                   const SearchNode& node) const -> float {
  float remainingDistance = 0.0F;
  float lookahead = 0.0F;
  for (size_t i = node.level; i < jobs.size(); ++i) {
    const auto& job = jobs[i];
    lookahead += job.meanLookaheadCost;
    // Options are sorted by distance. Use the first available site or pair.
    for (const auto& option : job.options) {
      if constexpr (std::is_same_v<Job, AtomJob>) {
        if (std::get<0>(option.target).get().isEntanglement()) {
          break; // A reused atom can stay at its current site.
        }
        if (node.consumedFreeSites.contains(option.site)) {
          continue;
        }
        remainingDistance = std::max(remainingDistance, option.distance);
      } else {
        if (node.consumedFreeSites.contains(option.sites[0]) ||
            node.consumedFreeSites.contains(option.sites[1])) {
          continue;
        }
        remainingDistance =
            std::max(remainingDistance, std::ranges::max(option.distance));
      }
      break;
    }
  }
  float placedDistance = 0.0F;
  for (const auto d : node.maxDistancesOfPlacedAtomsPerGroup) {
    placedDistance = std::max(placedDistance, d);
  }
  const auto travel =
      remainingDistance <= placedDistance
          ? 0.F
          : std::sqrt(remainingDistance) - std::sqrt(placedDistance);
  const auto unplaced = static_cast<float>(jobs.size() - node.level);
  return travel + lookahead +
         config_.deepeningFactor *
             (sumStdDeviationForGroups(scaleFactors, node.groups) +
              config_.deepeningValue) *
             unplaced;
}

auto HeuristicPlacer::getNeighbors(
    const std::vector<AtomJob>& atomJobs,
    const std::shared_ptr<const SearchNode>& node)
    -> std::vector<std::shared_ptr<const SearchNode>> {
  const size_t atomToBePlacedNext = node->level;
  assert(atomToBePlacedNext < atomJobs.size());
  const auto& atomJob = atomJobs[atomToBePlacedNext];
  std::vector<std::shared_ptr<const SearchNode>> neighbors;
  neighbors.reserve(atomJob.options.size());
  for (size_t i = 0; i < atomJob.options.size(); ++i) {
    const auto& option = atomJob.options[i];
    const auto& [target, site, distance, lookaheadCost] = option;
    const bool reuse = std::get<0>(target).get().isEntanglement();
    // skip the sites that are already consumed
    if (!reuse && node->consumedFreeSites.contains(site)) {
      continue;
    }
    SearchNode child = *node;
    child.parent = node;
    if (!reuse) {
      child.consumedFreeSites.emplace(site);
      // check whether the current placement is compatible with any existing
      // group
      checkCompatibilityAndAddPlacement(
          atomJob.currentSite.front(), site.front(), atomJob.currentSite.back(),
          site.back(), distance, child.groups,
          child.maxDistancesOfPlacedAtomsPerGroup);
    }
    child.option = i;
    ++child.level;
    child.lookaheadCost += lookaheadCost;
    // add the child to the list of children to be returned
    neighbors.emplace_back(
        std::make_shared<const SearchNode>(std::move(child)));
  }
  return neighbors;
}

auto HeuristicPlacer::getNeighbors(
    const std::vector<GateJob>& gateJobs,
    const std::shared_ptr<const SearchNode>& node)
    -> std::vector<std::shared_ptr<const SearchNode>> {
  const size_t gateToBePlacedNext = node->level;
  assert(gateToBePlacedNext < gateJobs.size());
  const auto& gateJob = gateJobs[gateToBePlacedNext];
  std::vector<std::shared_ptr<const SearchNode>> neighbors;
  // Get the current placement of the atoms that must be placed next
  const auto& [currentSiteOfLeftAtom, currentSiteOfRightAtom] =
      gateJob.currentSites;
  neighbors.reserve(gateJob.options.size());
  for (size_t i = 0; i < gateJob.options.size(); ++i) {
    const auto& option = gateJob.options[i];
    const auto& [leftSite, rightSite] = option.sites;
    // skip if one of the sites is already consumed
    if (node->consumedFreeSites.contains(leftSite) ||
        node->consumedFreeSites.contains(rightSite)) {
      continue;
    }
    SearchNode child = *node;
    child.parent = node;
    ++child.level;
    child.option = i;
    child.consumedFreeSites.emplace(leftSite);
    child.consumedFreeSites.emplace(rightSite);
    // check whether the current placement is compatible with any existing
    // horizontal group
    checkCompatibilityAndAddPlacement(
        currentSiteOfLeftAtom.front(), leftSite.front(),
        currentSiteOfLeftAtom.back(), leftSite.back(), option.distance.front(),
        child.groups, child.maxDistancesOfPlacedAtomsPerGroup);
    checkCompatibilityAndAddPlacement(
        currentSiteOfRightAtom.front(), rightSite.front(),
        currentSiteOfRightAtom.back(), rightSite.back(), option.distance.back(),
        child.groups, child.maxDistancesOfPlacedAtomsPerGroup);
    child.lookaheadCost += option.lookaheadCost;
    // add the final child to the list of children to be returned
    neighbors.emplace_back(
        std::make_shared<const SearchNode>(std::move(child)));
  }
  return neighbors;
}

auto HeuristicPlacer::checkCompatibilityWithGroup(
    const size_t key, const size_t value, const std::map<size_t, size_t>& group)
    -> std::optional<
        std::pair<std::map<size_t, size_t>::const_iterator, bool>> {
  const auto it = group.lower_bound(key);
  if (it != group.end() && it->first == key) {
    if (it->second == value) {
      return std::pair{it, true};
    }
    return std::nullopt;
  }
  // Distinct lines must keep their order in both dimensions.
  if ((it != group.end() && value >= it->second) ||
      (it != group.begin() && value <= std::prev(it)->second)) {
    return std::nullopt;
  }
  return std::pair{it, false};
}

auto HeuristicPlacer::checkCompatibilityAndAddPlacement(
    const size_t hKey, const size_t hValue, const size_t vKey,
    const size_t vValue, const float distance,
    std::vector<CompatibilityGroup>& groups, std::vector<float>& maxDistances)
    -> bool {
  size_t i = 0;
  for (auto& group : groups) {
    auto& [hGroup, vGroup] = group;
    if (const auto& hCompatible =
            checkCompatibilityWithGroup(hKey, hValue, hGroup);
        hCompatible) {
      if (const auto& vCompatible =
              checkCompatibilityWithGroup(vKey, vValue, vGroup)) {
        const auto& [hIt, hExists] = *hCompatible;
        const auto& [vIt, vExists] = *vCompatible;
        // the new placement is compatible with this group
        if (!hExists) {
          hGroup.emplace_hint(hIt, hKey, hValue);
        }
        if (!vExists) {
          vGroup.emplace_hint(vIt, vKey, vValue);
        }
        maxDistances[i] = std::max(maxDistances[i], distance);
        return true;
      }
    }
    ++i;
  }
  // no compatible group could be found, and a new group is created
  auto& [hGroup, vGroup] = groups.emplace_back();
  hGroup.emplace(hKey, hValue);
  vGroup.emplace(vKey, vValue);
  maxDistances.emplace_back(distance);
  return false;
}

auto HeuristicPlacer::Config::createWithAStarDefaults() -> Config {
  Config config;
  config.method = Method::ASTAR;
  config.deepeningFactor = 0.8F;
  config.deepeningValue = 0.2F;
  config.lookaheadFactor = 0.2F;
  return config;
}
auto HeuristicPlacer::Config::createWithIDSDefaults() -> Config {
  Config config;
  config.method = Method::IDS;
  config.deepeningFactor = 0.01F;
  config.deepeningValue = 0.0F;
  config.lookaheadFactor = 0.4F;
  return config;
}
auto HeuristicPlacer::Config::createForMethod(const Method method) -> Config {
  return method == Method::ASTAR ? createWithAStarDefaults()
                                 : createWithIDSDefaults();
}
HeuristicPlacer::HeuristicPlacer(const Architecture& architecture,
                                 const Config& config)
    : architecture_(architecture), config_(config) {
  if (config.useWindow &&
      (!std::isfinite(config.windowRatio) || config.windowRatio <= 0.0)) {
    throw std::invalid_argument("Window ratio must be finite and positive.");
  }
}

auto HeuristicPlacer::place(
    Placement initialPlacement,
    const std::vector<TwoQubitGateLayer>& twoQubitGateLayers,
    const std::vector<std::unordered_set<qc::Qubit>>& reuseQubits)
    -> std::vector<Placement> {
  std::vector<Placement> placement;
  placement.reserve((2 * twoQubitGateLayers.size()) + 1);
  placement.emplace_back(std::move(initialPlacement));
  const std::unordered_set<qc::Qubit> noReuse;
  const TwoQubitGateLayer noGates;
  for (size_t layer = 0; layer < twoQubitGateLayers.size(); ++layer) {
    const auto& previousReuse = layer == 0 ? noReuse : reuseQubits[layer - 1];
    const auto& reuse =
        layer == reuseQubits.size() ? noReuse : reuseQubits[layer];
    const auto& gates = twoQubitGateLayers[layer];
    const auto& next = layer + 1 == twoQubitGateLayers.size()
                           ? noGates
                           : twoQubitGateLayers[layer + 1];
    placement.push_back(placeGatesInEntanglementZone(
        placement.back(), previousReuse, gates, reuse, next));
    placement.push_back(
        placeAtomsInStorageZone(placement.back(), reuse, gates, next));
    SPDLOG_DEBUG("Placed layer: {}", layer);
  }
  return placement;
}
} // namespace na::zoned
