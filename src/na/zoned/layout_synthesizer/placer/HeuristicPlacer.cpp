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

#include "ir/Definitions.hpp"
#include "na/zoned/Architecture.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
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
#include <unordered_set>
#include <utility>
#include <vector>

namespace na::zoned {
namespace {
// Visit each free site once. Stop at the array boundary even when the
// requested number of options exceeds the number of free sites.
void addWindowOptions(const Site& center, const SiteSet& occupied,
                      const HeuristicPlacer::Config& config, const size_t nJobs,
                      const size_t step, const auto& options, const auto& add) {
  const auto& [slm, row, col] = center;
  const auto visit = [&](size_t top, size_t bottom, size_t left, size_t right) {
    for (size_t r = top; r < bottom; ++r) {
      for (size_t c = left; c < right; ++c) {
        if (!occupied.contains(std::tie(slm, r, c))) {
          add(r, c);
        }
      }
    }
  };
  const auto rows = slm.get().nRows;
  const auto cols = slm.get().nCols;
  if (!config.useWindow) {
    visit(0, rows, 0, cols);
    return;
  }
  auto width = config.windowMinWidth;
  auto height = static_cast<size_t>(
      std::min(std::round(config.windowRatio * static_cast<double>(width)),
               2.0 * static_cast<double>(rows)));
  const auto bounds = [](size_t index, size_t extent, size_t limit) {
    const auto radius = extent / 2;
    return std::pair{index - std::min(index, radius),
                     std::min(index + radius + 1, limit)};
  };
  auto [top, bottom] = bounds(row, height, rows);
  auto [left, right] = bounds(col, width, cols);
  visit(top, bottom, left, right);
  const auto minimum = config.windowShare * static_cast<double>(nJobs);
  while (static_cast<double>(options.size()) < minimum &&
         (top != 0 || bottom != rows || left != 0 || right != cols)) {
    if (left == 0 && right == cols) {
      height += 2;
    } else if (top == 0 && bottom == rows) {
      width += 2;
    } else if (config.windowRatio < 1.0) {
      width += step;
      height = static_cast<size_t>(
          std::round(config.windowRatio * static_cast<double>(width)));
    } else {
      height += step;
      width = static_cast<size_t>(
          std::round(static_cast<double>(height) / config.windowRatio));
    }
    const auto [newTop, newBottom] = bounds(row, height, rows);
    const auto [newLeft, newRight] = bounds(col, width, cols);
    // New rows include the corners. Only extend the old rows sideways.
    visit(newTop, top, newLeft, newRight);
    visit(bottom, newBottom, newLeft, newRight);
    if (newLeft < left) {
      visit(top, bottom, newLeft, left);
    }
    if (right < newRight) {
      visit(top, bottom, right, newRight);
    }
    top = newTop;
    bottom = newBottom;
    left = newLeft;
    right = newRight;
  }
}
} // namespace

auto HeuristicPlacer::isGoal(const size_t nGates, const GateNode& node)
    -> bool {
  return node.level == nGates;
}
auto HeuristicPlacer::isGoal(const size_t nAtoms, const AtomNode& node)
    -> bool {
  return node.level == nAtoms;
}
auto HeuristicPlacer::discretizePlacementOfAtoms(
    const Placement& placement, const std::vector<qc::Qubit>& atoms) const
    -> std::pair<RowColumnMap<uint8_t>, RowColumnMap<uint8_t>> {
  std::map<size_t, RowColumnSet> rows;
  std::map<size_t, RowColumnSet> columns;
  for (const auto atom : atoms) {
    const auto& [slm, r, c] = placement[atom];
    const auto& [x, y] = architecture_.get().exactSLMLocation(slm, r, c);
    rows.try_emplace(y).first->second.emplace(std::cref(slm), r);
    columns.try_emplace(x).first->second.emplace(std::cref(slm), c);
  }
  RowColumnMap<uint8_t> rowIndices;
  uint8_t rowIndex = 0;
  for (const auto& sites : rows | std::views::values) {
    for (const auto& site : sites) {
      rowIndices.emplace(site, rowIndex);
    }
    ++rowIndex;
  }
  RowColumnMap<uint8_t> columnIndices;
  uint8_t columnIndex = 0;
  for (const auto& sites : columns | std::views::values) {
    for (const auto& site : sites) {
      columnIndices.emplace(site, columnIndex);
    }
    ++columnIndex;
  }
  return {std::move(rowIndices), std::move(columnIndices)};
}

auto HeuristicPlacer::discretizeNonOccupiedStorageSites(
    const SiteSet& occupiedSites) const
    -> std::pair<RowColumnMap<uint8_t>, SLMMap<StorageColumns>> {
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
  RowColumnMap<uint8_t> rowIndices;
  uint8_t rowIndex = 0;
  for (const auto& lines : rows | std::views::values) {
    for (const auto& row : lines) {
      rowIndices.emplace(row, rowIndex);
    }
    ++rowIndex;
  }
  uint8_t columnIndex = 0;
  for (const auto& lines : columns | std::views::values) {
    for (const auto& [slm, column] : lines) {
      columnIndices.at(slm).add(column, columnIndex);
    }
    ++columnIndex;
  }
  for (auto& [slm, indices] : columnIndices) {
    const auto last =
        indices.nearest.empty() ? uint8_t{0} : indices.nearest.back();
    indices.nearest.resize(slm.get().nCols, last);
  }
  return {std::move(rowIndices), std::move(columnIndices)};
}

void HeuristicPlacer::StorageColumns::add(const size_t column,
                                          const uint8_t index) {
  if (!free.empty()) {
    // The lower free column wins ties at the midpoint of a gap.
    nearest.resize(std::midpoint(free.back(), column) + 1, nearest.back());
  }
  nearest.resize(column + 1, index);
  free.push_back(column);
}

auto HeuristicPlacer::discretizeNonOccupiedEntanglementSites(
    const SiteSet& occupiedSites) const
    -> std::pair<RowColumnMap<uint8_t>, RowColumnMap<uint8_t>> {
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
  RowColumnMap<uint8_t> rowIndices;
  uint8_t rowIndex = 0;
  for (const auto& sites : rows | std::views::values) {
    for (const auto& site : sites) {
      rowIndices.emplace(site, rowIndex);
    }
    ++rowIndex;
  }
  RowColumnMap<uint8_t> columnIndices;
  uint8_t columnIndex = 0;
  for (const auto& sites : columns | std::views::values) {
    for (const auto& site : sites) {
      columnIndices.emplace(site, columnIndex);
    }
    ++columnIndex;
  }
  return {std::move(rowIndices), std::move(columnIndices)};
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
    addWindowOptions(
        nearest, occupiedEntanglementSites, config_, nJobs, 1, job.options,
        [&](size_t r, size_t c) {
          const auto [targets, distances] =
              assignGate(gate, {std::get<0>(nearest), r, c});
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
  const auto deepeningFactor = config_.deepeningFactor;
  const auto deepeningValue = config_.deepeningValue;
  std::shared_ptr<const GateNode> node;
  switch (config_.method) {
  case Config::Method::IDS:
    node = iterativeDivingSearch<GateNode>(
        std::make_shared<const GateNode>(),
        [&gateJobs](const auto& node) { return getNeighbors(gateJobs, node); },
        [nJobs](const auto& node) { return isGoal(nJobs, node); },
        [](const auto& node) { return getCost(node); },
        [&gateJobs, deepeningFactor, deepeningValue,
         &scaleFactors](const auto& node) {
          return getHeuristic(gateJobs, deepeningFactor, deepeningValue,
                              scaleFactors, node);
        },
        config_.trials, config_.queueCapacity);
    break;
  case Config::Method::ASTAR:
    node = aStarTreeSearch<GateNode>(
        std::make_shared<const GateNode>(),
        [&gateJobs](const auto& node) { return getNeighbors(gateJobs, node); },
        [nJobs](const auto& node) { return isGoal(nJobs, node); },
        [](const auto& node) { return getCost(node); },
        [&gateJobs, deepeningFactor, deepeningValue,
         &scaleFactors](const auto& node) {
          return getHeuristic(gateJobs, deepeningFactor, deepeningValue,
                              scaleFactors, node);
        },
        config_.maxNodes);
    break;
  default:
    qc::unreachable();
  }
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
  const bool multipleArrays = architecture_.get().storageZones.size() > 1;
  SLMMap<size_t> storageDemand;
  double maxDistance = 0.0;
  size_t atomIndexWithMaxDistance = 0;
  for (const auto& gate : twoQubitGates) {
    for (const auto qubit : gate) {
      const auto& [slm, r, c] = previousPlacement[qubit];
      const auto& [nearestSLM, nearestRow, nearestCol] =
          architecture_.get().nearestStorageSite(slm, r, c);
      if (multipleArrays) {
        ++storageDemand[nearestSLM];
      }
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
      if (multipleArrays) {
        ++storageDemand[slm];
      }
    }
  }
  //===------------------------------------------------------------------===//
  // Discretize the free sites for the atoms to be placed
  //===------------------------------------------------------------------===//
  const auto& [discreteTargetRows, columnsBySLM] =
      discretizeNonOccupiedStorageSites(occupiedStorageSites);
  uint8_t maxDiscreteTargetColumn = 0;
  for (const auto& columns : columnsBySLM | std::views::values) {
    maxDiscreteTargetColumn =
        std::max(maxDiscreteTargetColumn, columns.nearest.back());
  }

  const size_t nJobs = atomsToPlace.size();
  std::vector<AtomJob> atomJobs;
  atomJobs.reserve(nJobs);
  uint8_t minDiscreteColumnOfNearestSite = std::numeric_limits<uint8_t>::max();
  uint8_t maxDiscreteColumnOfNearestSite = 0;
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
    const auto addOption = [&](const SLM& slm, size_t r, size_t c,
                               uint8_t column) {
      const auto distance = architecture_.get().distance(
          previousSLM, previousRow, previousCol, slm, r, c);
      job.options.push_back({{slm, r, c},
                             {discreteTargetRows.at({slm, r}), column},
                             static_cast<float>(distance)});
    };
    if (multipleArrays && storageDemand.at(nearestSLM) >
                              nearestSLM.get().nRows * nearestSLM.get().nCols) {
      // The nearest array cannot hold all returning atoms. Allow this job to
      // use any free storage site, including those outside its window.
      for (const auto& [slm, row] : discreteTargetRows | std::views::keys) {
        const auto& columns = columnsBySLM.at(slm);
        for (const auto col : columns.free) {
          if (!occupiedStorageSites.contains({slm, row, col})) {
            addOption(slm, row, col, columns.nearest[col]);
          }
        }
      }
    } else {
      addWindowOptions(nearest, occupiedStorageSites, config_, nJobs, 2,
                       job.options, [&](size_t r, size_t c) {
                         addOption(nearestSLM, r, c, columnIndices[c]);
                       });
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
  const auto deepeningFactor = config_.deepeningFactor;
  const auto deepeningValue = config_.deepeningValue;

  std::shared_ptr<const AtomNode> node;
  switch (config_.method) {
  case Config::Method::IDS:
    node = iterativeDivingSearch<AtomNode>(
        std::make_shared<const AtomNode>(),
        [&atomJobs](const auto& node) { return getNeighbors(atomJobs, node); },
        [nJobs](const auto& node) { return isGoal(nJobs, node); },
        [](const auto& node) { return getCost(node); },
        [&atomJobs, deepeningFactor, deepeningValue,
         &scaleFactors](const auto& node) {
          return getHeuristic(atomJobs, deepeningFactor, deepeningValue,
                              scaleFactors, node);
        },
        config_.trials, config_.queueCapacity);
    break;
  case Config::Method::ASTAR:
    node = aStarTreeSearch<AtomNode>(
        std::make_shared<const AtomNode>(),
        [&atomJobs](const auto& node) { return getNeighbors(atomJobs, node); },
        [nJobs](const auto& node) { return isGoal(nJobs, node); },
        [](const auto& node) { return getCost(node); },
        [&atomJobs, deepeningFactor, deepeningValue,
         &scaleFactors](const auto& node) {
          return getHeuristic(atomJobs, deepeningFactor, deepeningValue,
                              scaleFactors, node);
        },
        config_.maxNodes);
    break;
  default:
    qc::unreachable();
  }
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

auto HeuristicPlacer::getCost(const GateNode& node) -> float {
  float cost = node.lookaheadCost;
  for (const auto d : node.maxDistancesOfPlacedAtomsPerGroup) {
    cost += std::sqrt(d);
  }
  return cost;
}

auto HeuristicPlacer::getCost(const AtomNode& node) -> float {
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
      diffs.reserve(groups.size());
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

auto HeuristicPlacer::getHeuristic(const std::vector<AtomJob>& atomJobs,
                                   const float deepeningFactor,
                                   const float deepeningValue,
                                   const std::array<float, 2>& scaleFactors,
                                   const AtomNode& node) -> float {
  const auto nAtomJobs = atomJobs.size();
  const auto nUnplacedAtoms = static_cast<float>(nAtomJobs - node.level);
  float maxDistanceOfUnplacedAtom = 0.0F;
  float accMinLookaheadCost = 0.0F;
  for (size_t i = node.level; i < nAtomJobs; ++i) {
    const auto& job = atomJobs[i];
    accMinLookaheadCost += job.meanLookaheadCost;
    for (const auto& option : job.options) {
      if (std::get<0>(option.target).get().isEntanglement()) {
        // A reused atom can stay at its current site.
        break;
      }
      if (!node.consumedFreeSites.contains(option.site)) {
        // this assumes that the first found free site is the nearest free site
        // for that atom. This requires that the job options are sorted by
        // distance.
        maxDistanceOfUnplacedAtom =
            std::max(maxDistanceOfUnplacedAtom, option.distance);
        break; // exit when the first free site is found
      }
    }
  }
  float maxDistanceOfPlacedAtom = 0.0F;
  for (const auto d : node.maxDistancesOfPlacedAtomsPerGroup) {
    maxDistanceOfPlacedAtom = std::max(maxDistanceOfPlacedAtom, d);
  }
  float heuristic = maxDistanceOfUnplacedAtom <= maxDistanceOfPlacedAtom
                        ? 0.F
                        : std::sqrt(maxDistanceOfUnplacedAtom) -
                              std::sqrt(maxDistanceOfPlacedAtom);
  heuristic += accMinLookaheadCost;
  heuristic +=
      deepeningFactor *
      (sumStdDeviationForGroups(scaleFactors, node.groups) + deepeningValue) *
      nUnplacedAtoms;
  return heuristic;
}

auto HeuristicPlacer::getHeuristic(const std::vector<GateJob>& gateJobs,
                                   const float deepeningFactor,
                                   const float deepeningValue,
                                   const std::array<float, 2>& scaleFactors,
                                   const GateNode& node) -> float {
  const auto nGateJobs = gateJobs.size();
  const auto nUnplacedGates = static_cast<float>(nGateJobs - node.level);
  float maxDistanceOfUnplacedAtom = 0.0F;
  float accMeanLookaheadCost = 0.0F;
  for (size_t i = node.level; i < nGateJobs; ++i) {
    const auto& job = gateJobs[i];
    accMeanLookaheadCost += job.meanLookaheadCost;
    for (const auto& option : job.options) {
      // this assumes that the first found pair of free sites is the nearest
      // pair of free sites for that gate. This requires that the job options
      // are sorted by distance.
      if (std::ranges::all_of(option.sites,
                              [&node](const DiscreteSite& site) -> bool {
                                return !node.consumedFreeSites.contains(site);
                              })) {
        maxDistanceOfUnplacedAtom =
            std::max(maxDistanceOfUnplacedAtom,
                     *std::ranges::max_element(option.distance));
        break; // exit when the first free site pair is found
      }
    }
  }
  float maxDistanceOfPlacedAtom = 0.0F;
  for (const auto d : node.maxDistancesOfPlacedAtomsPerGroup) {
    maxDistanceOfPlacedAtom = std::max(maxDistanceOfPlacedAtom, d);
  }
  float heuristic = maxDistanceOfUnplacedAtom <= maxDistanceOfPlacedAtom
                        ? 0.F
                        : std::sqrt(maxDistanceOfUnplacedAtom) -
                              std::sqrt(maxDistanceOfPlacedAtom);
  heuristic += accMeanLookaheadCost;
  heuristic +=
      deepeningFactor *
      (sumStdDeviationForGroups(scaleFactors, node.groups) + deepeningValue) *
      nUnplacedGates;
  return heuristic;
}

auto HeuristicPlacer::getNeighbors(const std::vector<AtomJob>& atomJobs,
                                   const std::shared_ptr<const AtomNode>& node)
    -> std::vector<std::shared_ptr<const AtomNode>> {
  const size_t atomToBePlacedNext = node->level;
  assert(atomToBePlacedNext < atomJobs.size());
  const auto& atomJob = atomJobs[atomToBePlacedNext];
  std::vector<std::shared_ptr<const AtomNode>> neighbors;
  assert(atomJob.options.size() <= std::numeric_limits<uint16_t>::max());
  for (uint16_t i = 0; i < static_cast<uint16_t>(atomJob.options.size()); ++i) {
    const auto& option = atomJob.options[i];
    const auto& [target, site, distance, lookaheadCost] = option;
    const bool reuse = std::get<0>(target).get().isEntanglement();
    // skip the sites that are already consumed
    if (!reuse && node->consumedFreeSites.contains(site)) {
      continue;
    }
    // make a copy of the node, the parent of the child
    AtomNode child = *node; // make a copy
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
    neighbors.emplace_back(std::make_shared<const AtomNode>(std::move(child)));
  }
  return neighbors;
}

auto HeuristicPlacer::getNeighbors(const std::vector<GateJob>& gateJobs,
                                   const std::shared_ptr<const GateNode>& node)
    -> std::vector<std::shared_ptr<const GateNode>> {
  const size_t gateToBePlacedNext = node->level;
  assert(gateToBePlacedNext < gateJobs.size());
  const auto& gateJob = gateJobs[gateToBePlacedNext];
  std::vector<std::shared_ptr<const GateNode>> neighbors;
  // Get the current placement of the atoms that must be placed next
  const auto& [currentSiteOfLeftAtom, currentSiteOfRightAtom] =
      gateJob.currentSites;
  assert(gateJob.options.size() <= std::numeric_limits<uint16_t>::max());
  for (uint16_t i = 0; i < static_cast<uint16_t>(gateJob.options.size()); ++i) {
    const auto& option = gateJob.options[i];
    const auto& [leftSite, rightSite] = option.sites;
    // skip if one of the sites is already consumed
    if (node->consumedFreeSites.contains(leftSite) ||
        node->consumedFreeSites.contains(rightSite)) {
      continue;
    }
    // make a copy of the node, the parent of the child as use this as a
    // starting point for the new node
    GateNode child = *node; // make a copy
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
    neighbors.emplace_back(std::make_shared<const GateNode>(std::move(child)));
  }
  return neighbors;
}

auto HeuristicPlacer::checkCompatibilityWithGroup(
    const uint8_t key, const uint8_t value,
    const std::map<uint8_t, uint8_t>& group)
    -> std::optional<
        std::pair<std::map<uint8_t, uint8_t>::const_iterator, bool>> {
  if (auto it = group.lower_bound(key); it != group.end()) {
    // an assignment for this key already exists in this group
    if (const auto& [upperKey, upperValue] = *it; upperKey == key) {
      if (upperValue == value) {
        // the new placement is compatible with this group and key already
        // exists
        return std::pair{it, true};
      }
    } else {
      // if (upperKey > key)
      if (it != group.begin()) {
        // it can be safely decremented
        if (const auto lowerValue = std::prev(it)->second;
            lowerValue < value && value < upperValue) {
          // the new placement is compatible with this group
          return std::pair{it, false};
        }
      } else {
        // if (it == hGroup.begin())
        if (value < upperValue) {
          // the new placement is compatible with this group
          return std::pair{it, false};
        }
      }
    }
  } else {
    // if (it == hGroup.end())
    // it can be safely decremented because the group must contain
    // at least one element
    if (const auto lowerValue = std::prev(it)->second; lowerValue < value) {
      // the new placement is compatible with this group
      return std::pair{it, false};
    }
  }
  return std::nullopt;
}

auto HeuristicPlacer::checkCompatibilityAndAddPlacement(
    const uint8_t hKey, const uint8_t hValue, const uint8_t vKey,
    const uint8_t vValue, const float distance,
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
    const size_t nQubits,
    const std::vector<TwoQubitGateLayer>& twoQubitGateLayers,
    const std::vector<std::unordered_set<qc::Qubit>>& reuseQubits)
    -> std::vector<Placement> {
  std::vector<Placement> placement;
  placement.reserve((2 * twoQubitGateLayers.size()) + 1);
  placement.emplace_back(architecture_.get().makeInitialPlacement(nQubits));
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
