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

#include "LayerPlacement.hpp"
#include "PlacementWindow.hpp"
#include "ir/Definitions.hpp"
#include "na/zoned/Architecture.hpp"
#include "na/zoned/CZPulsePlanning.hpp"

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
#include <span>
#include <spdlog/spdlog.h>
#include <stdexcept>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace na::zoned {
namespace {
using LinesByCoordinate =
    std::map<size_t,
             std::vector<std::pair<std::reference_wrapper<const SLM>, size_t>>>;

/// Record each row and column that contains at least one free trap.
void collectFreeLines(const SLM& slm, const SiteSet& occupied,
                      LinesByCoordinate& rows, LinesByCoordinate& columns) {
  for (size_t r = 0; r < slm.nRows; ++r) {
    for (size_t c = 0; c < slm.nCols; ++c) {
      if (!occupied.contains({slm, r, c})) {
        rows[slm.location.second + slm.siteSeparation.second * r].emplace_back(
            slm, r);
        break;
      }
    }
  }
  for (size_t c = 0; c < slm.nCols; ++c) {
    for (size_t r = 0; r < slm.nRows; ++r) {
      if (!occupied.contains({slm, r, c})) {
        columns[slm.location.first + slm.siteSeparation.first * c].emplace_back(
            slm, c);
        break;
      }
    }
  }
}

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
    rows[y].emplace(slm, r);
    columns[x].emplace(slm, c);
  }
  return {lineIndices(rows), lineIndices(columns)};
}

auto HeuristicPlacer::discretizeNonOccupiedStorageSites(
    const SiteSet& occupiedSites) const
    -> std::pair<RowColumnMap<size_t>, SLMMap<StorageColumns>> {
  LinesByCoordinate rows;
  LinesByCoordinate columns;
  SLMMap<StorageColumns> columnIndices;
  for (const auto& slm : architecture_.get().storageZones) {
    columnIndices[*slm].nearest.reserve(slm->nCols);
    collectFreeLines(*slm, occupiedSites, rows, columns);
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
  LinesByCoordinate rows;
  LinesByCoordinate columns;
  for (const auto& zone : architecture_.get().entanglementZones) {
    for (const auto& slm : *zone) {
      collectFreeLines(slm, occupiedSites, rows, columns);
    }
  }
  return {lineIndices(rows), lineIndices(columns)};
}

auto HeuristicPlacer::placeGatesInEntanglementZone(
    const Placement& previousPlacement, const TwoQubitGateLayer& twoQubitGates,
    const std::unordered_set<qc::Qubit>& nextReuseQubits,
    const TwoQubitGateLayer& nextTwoQubitGates) -> Placement {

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
  auto [currentPlacement, occupiedEntanglementSites, unplaced] =
      GatePlacement(arch, previousPlacement, twoQubitGates);
  for (const auto& gate : unplaced) {
    const auto& [first, second] = gate;
    const auto& [firstSLM, firstRow, firstCol] = previousPlacement[first];
    const auto& [secondSLM, secondRow, secondCol] = previousPlacement[second];
    const auto nearest = arch.nearestEntanglementSite(
        firstSLM, firstRow, firstCol, secondSLM, secondRow, secondCol);
    gatesToPlace.emplace_back(
        std::ranges::max(assignGate(gate, nearest).second), gate);
    atomsToPlace.emplace_back(first);
    atomsToPlace.emplace_back(second);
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
    std::ranges::sort(job.options, {}, [](const GateJob::Option& option) {
      return std::ranges::max(option.distance);
    });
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
  const auto choices = search(gateJobs, scaleFactors);
  for (size_t i = 0; i < gateJobs.size(); ++i) {
    const auto& job = gateJobs[i];
    const auto& option = job.options[choices[i]];
    const auto& [slm, row, col] = option.firstTarget;
    currentPlacement[job.qubits[0]] = option.firstTarget;
    currentPlacement[job.qubits[1]] = arch.otherEntanglementSite(slm, row, col);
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
  const auto keep = selectAtomsToKeepInEntanglementZone(
      arch, previousPlacement, reuseQubits, nextTwoQubitGates);
  double maxDistance = 0.0;
  size_t atomIndexWithMaxDistance = 0;
  for (const auto& gate : twoQubitGates) {
    for (const auto qubit : gate) {
      if (keep.contains(qubit)) {
        continue;
      }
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
  if (atomsToPlace.empty()) {
    return currentPlacement;
  }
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
  SiteSet distinctTargets;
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
    const bool reuse = reuseQubits.contains(atom);
    if (reuse) {
      job.options.push_back({previousPlacement[atom], {}, 0.0F});
    }
    const auto add = [&](const Site& site) {
      const auto& [slm, r, c] = site;
      const auto distance =
          arch.distance(previousSLM, previousRow, previousCol, slm, r, c);
      job.options.push_back(
          {site,
           {discreteTargetRows.at({slm, r}), columnsBySLM.at(slm).nearest[c]},
           static_cast<float>(distance)});
    };
    PlacementWindow window{config_.windowMinWidth, config_.windowRatio,
                           config_.windowShare, config_.useWindow};
    window.visit(arch, nearest, occupiedStorageSites, nJobs, add);
    // Give each mandatory return with a narrow window a distinct candidate.
    // A job with at least nJobs options can always use a remaining trap.
    // These choices only check feasibility. The search can use any option.
    if (!reuse && window.share > 0 && job.options.size() < nJobs) {
      const auto free =
          std::ranges::find_if_not(job.options, [&](const auto& option) {
            return distinctTargets.contains(option.target);
          });
      if (free != job.options.end()) {
        distinctTargets.insert(free->target);
      } else {
        job.options.clear();
        window.share = 1.0;
        window.visit(arch, nearest, occupiedStorageSites, nJobs, add);
      }
    }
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
  const auto choices = search(atomJobs, scaleFactors);
  for (size_t i = 0; i < atomJobs.size(); ++i) {
    const auto& job = atomJobs[i];
    currentPlacement[job.atom] = job.options[choices[i]].target;
  }
  return currentPlacement;
}

template <class Job>
auto HeuristicPlacer::search(std::vector<Job>& jobs,
                             const std::array<float, 2>& scaleFactors) const
    -> std::vector<size_t> {
  // Index only the candidate traps. A pair is reserved in either orientation.
  std::unordered_map<DiscreteSite, size_t> targets;
  for (auto& job : jobs) {
    for (auto& option : job.options) {
      DiscreteSite site;
      if constexpr (std::is_same_v<Job, AtomJob>) {
        if (std::get<0>(option.target).get().isEntanglement()) {
          continue;
        }
        site = option.site;
      } else {
        site = std::min(option.sites[0], option.sites[1]);
      }
      option.targetIndex =
          targets.try_emplace(site, targets.size() + 1).first->second;
    }
  }
  // Materialize a placement only when expanding it. All children share
  // this state and store just their option index.
  const auto neighbors = [&](const Candidate& current, const auto& visit) {
    auto parent = std::make_shared<PlacementState>();
    if (current.parent) {
      *parent = *current.parent;
      const auto& job = jobs[parent->choices.size()];
      const auto& option = job.options[current.optionIndex];
      parent->choices.push_back(current.optionIndex);
      parent->lookaheadCost += option.lookaheadCost;
      if (option.targetIndex != 0) {
        parent->occupied[option.targetIndex] = true;
        addMoves(parent->groups, job, option, scaleFactors);
      }
    } else {
      parent->occupied.resize(targets.size() + 1);
    }
    const auto level = parent->choices.size();
    const auto later = std::span{jobs}.subspan(level + 1);
    const auto [lookahead, distances] =
        remainingCosts<Job>(later, parent->occupied);
    const auto& job = jobs[level];
    auto groups = parent->groups;
    for (size_t i = 0; i < job.options.size(); ++i) {
      const auto& option = job.options[i];
      if (parent->occupied[option.targetIndex]) {
        continue;
      }
      const auto changed = addMoves(groups, job, option, scaleFactors);
      float cost = parent->lookaheadCost + option.lookaheadCost;
      float placed = 0.F;
      float deviation = 0.F;
      for (const auto& group : groups) {
        cost += group.travelTime;
        placed = std::max(placed, group.travelTime);
        deviation += group.deviation[0];
        deviation += group.deviation[1];
      }
      const auto travel =
          std::max(0.F, std::sqrt(distances[option.targetIndex]) - placed);
      const auto heuristic = travel + lookahead +
                             config_.deepeningFactor *
                                 (deviation + config_.deepeningValue) *
                                 static_cast<float>(later.size());
      visit({static_cast<double>(cost) + static_cast<double>(heuristic),
             Candidate{parent, i}});
      // Restore just the groups touched by this option.
      groups.resize(parent->groups.size());
      for (const auto group : changed) {
        if (group < parent->groups.size()) {
          groups[group] = parent->groups[group];
        }
      }
    }
  };
  const auto goal = [&](const Candidate& node) {
    return node.parent && node.parent->choices.size() + 1 == jobs.size();
  };
  const auto best =
      config_.method == Config::Method::IDS
          ? iterativeDivingSearch(Candidate{}, neighbors, goal, config_.trials,
                                  config_.queueCapacity)
          : aStarTreeSearch(Candidate{}, neighbors, goal, config_.maxNodes);
  auto choices = best.parent->choices;
  choices.push_back(best.optionIndex);
  return choices;
}

template <class Job>
auto HeuristicPlacer::remainingCosts(std::span<const Job> jobs,
                                     const std::vector<bool>& occupied)
    -> std::pair<float, std::vector<float>> {
  const auto available = [&](const auto& option) {
    return !occupied[option.targetIndex];
  };
  const auto distance = [](const auto& option) {
    if constexpr (std::is_same_v<Job, AtomJob>) {
      return option.distance;
    } else {
      return std::ranges::max(option.distance);
    }
  };
  // Each child takes at most one target. Only jobs that prefer that
  // target need their second choice. A job with no choice contributes zero.
  float lookahead = 0.F;
  float farthest = 0.F;
  float farthestOther = 0.F;
  size_t farthestTarget = 0;
  std::vector<float> remaining(occupied.size());
  for (const auto& job : jobs) {
    lookahead += job.meanLookaheadCost;
    auto it = std::ranges::find_if(job.options, available);
    if (it == job.options.end() || it->targetIndex == 0) {
      continue;
    }
    const auto target = it->targetIndex;
    const auto d = distance(*it);
    if (d > farthest) {
      if (target != farthestTarget) {
        farthestOther = farthest;
      }
      farthest = d;
      farthestTarget = target;
    } else if (target != farthestTarget) {
      farthestOther = std::max(farthestOther, d);
    }
    it = std::find_if(std::next(it), job.options.end(), available);
    if (it != job.options.end()) {
      remaining[target] = std::max(remaining[target], distance(*it));
    }
  }
  // All other jobs keep their first choice. Only taking the farthest
  // target can reduce the maximum of those distances.
  const auto fallback = std::max(farthestOther, remaining[farthestTarget]);
  for (auto& value : remaining) {
    value = std::max(value, farthest);
  }
  remaining[farthestTarget] = fallback;
  return {lookahead, std::move(remaining)};
}

template <class Job>
auto HeuristicPlacer::addMoves(std::vector<CompatibilityGroup>& groups,
                               const Job& job,
                               const typename Job::Option& option,
                               const std::array<float, 2>& scaleFactors)
    -> std::array<size_t, 2> {
  const auto count = groups.size();
  if (option.targetIndex == 0) {
    return {count, count};
  }
  const auto moveAtom = [&](const DiscreteSite& from, const DiscreteSite& to,
                            const float distance) {
    for (size_t i = 0; i < groups.size(); ++i) {
      if (groups[i].add(from, to, distance, scaleFactors)) {
        return i;
      }
    }
    groups.emplace_back().add(from, to, distance, scaleFactors);
    return groups.size() - 1;
  };
  if constexpr (std::is_same_v<Job, AtomJob>) {
    return {moveAtom(job.currentSite, option.site, option.distance), count};
  } else {
    return {moveAtom(job.currentSites[0], option.sites[0], option.distance[0]),
            moveAtom(job.currentSites[1], option.sites[1], option.distance[1])};
  }
}

auto HeuristicPlacer::CompatibilityGroup::add(
    const DiscreteSite& from, const DiscreteSite& to, const float distance,
    const std::array<float, 2>& scaleFactors) -> bool {
  std::array<Lines::const_iterator, 2> positions;
  for (size_t i = 0; i < 2; ++i) {
    const auto& axis = lines[i];
    const auto it =
        std::ranges::lower_bound(axis, from[i], {}, &Lines::value_type::first);
    positions[i] = it;
    // Equal sources move together. Distinct lines must keep their order.
    if (it != axis.end() && it->first == from[i]) {
      if (it->second != to[i]) {
        return false;
      }
    } else if ((it != axis.end() && it->second <= to[i]) ||
               (it != axis.begin() && std::prev(it)->second >= to[i])) {
      return false;
    }
  }
  travelTime = std::max(travelTime, std::sqrt(distance));
  for (size_t i = 0; i < 2; ++i) {
    const auto it = positions[i];
    auto& group = lines[i];
    if (it != group.end() && it->first == from[i]) {
      continue;
    }
    group.emplace(it, from[i], to[i]);
    if (group.size() == 1) {
      continue;
    }
    const auto differences =
        group |
        std::views::transform([scale = scaleFactors[i]](const auto& line) {
          return static_cast<float>(line.second) -
                 scale * static_cast<float>(line.first);
        });
    const auto n = static_cast<float>(group.size());
    const auto mean =
        std::accumulate(differences.begin(), differences.end(), 0.F) / n;
    float squared = 0.F;
    for (const auto diff : differences) {
      squared += (diff - mean) * (diff - mean);
    }
    deviation[i] = std::sqrt(squared / n);
  }
  return true;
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
    const auto& reuse =
        layer == reuseQubits.size() ? noReuse : reuseQubits[layer];
    const auto& gates = twoQubitGateLayers[layer];
    const auto& next = layer + 1 == twoQubitGateLayers.size()
                           ? noGates
                           : twoQubitGateLayers[layer + 1];
    placement.push_back(
        placeGatesInEntanglementZone(placement.back(), gates, reuse, next));
    reassignCZTrapPairs(architecture_.get(), placement.front(), gates,
                        placement.back());
    placement.push_back(
        placeAtomsInStorageZone(placement.back(), reuse, gates, next));
    SPDLOG_DEBUG("Placed layer: {}", layer);
  }
  return placement;
}
} // namespace na::zoned
