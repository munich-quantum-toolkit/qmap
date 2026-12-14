/*
 * Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
 * Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
 * All rights reserved.
 *
 * SPDX-License-Identifier: MIT
 *
 * Licensed under the MIT License
 */

#include "na/zoned/layout_synthesizer/placer/VertexMatchingPlacer.hpp"

#include "GatePlacement.hpp"
#include "PlacementWindow.hpp"
#include "ir/Definitions.hpp"
#include "na/zoned/Architecture.hpp"
#include "na/zoned/Types.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <queue>
#include <stdexcept>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace na::zoned {
auto VertexMatchingPlacer::minimumWeightFullBipartiteMatching(
    const std::vector<std::vector<std::optional<double>>>& costMatrix)
    -> std::vector<std::size_t> {
  const std::size_t sizeX = costMatrix.size();
  if (sizeX == 0) {
    return {};
  }
  const auto sizeY = costMatrix.front().size();
  if (sizeX > sizeY) {
    throw std::invalid_argument(
        "A full matching needs at least as many columns as rows.");
  }
  std::vector list(sizeX, std::vector<std::size_t>{});
  for (std::size_t x = 0; x < sizeX; ++x) {
    if (costMatrix[x].size() != sizeY) {
      throw std::invalid_argument("Input matrix must be rectangular");
    }
    for (std::size_t y = 0; y < sizeY; ++y) {
      if (costMatrix[x][y]) {
        list[x].emplace_back(y);
      }
    }
    if (list[x].empty()) {
      throw std::invalid_argument("Input matrix must not contain empty rows");
    }
    std::sort(list[x].begin(), list[x].end(),
              [x, &costMatrix](const std::size_t a, const std::size_t b) {
                return costMatrix[x][a] < costMatrix[x][b];
              });
  }
  // initialize the set of free sources
  std::vector freeSources(sizeX, true);
  // initialize the set of free targets
  std::vector freeDestinations(sizeY, true);
  // initialize the matching
  std::vector<std::optional<std::size_t>> invMatching(sizeY, std::nullopt);
  std::size_t sizeMatching = 0;
  std::vector quantitiesX(sizeX, 0.0);
  std::vector quantitiesY(sizeY, 0.0);
  std::vector potentialsX(sizeX, 0.0);
  std::vector potentialsY(sizeY, 0.0);
  double maxPotential = 0.0;
  while (sizeMatching < sizeX) {
    std::vector<std::size_t> pathSetX(sizeX, 0);
    std::vector<std::size_t> pathSetY(sizeY, 0);
    // items have the form (<special>, <x>, <y>, <cost>)
    // if special, the iterator to the edge in list is stored in the
    // optional
    std::priority_queue<
        std::tuple<double, std::size_t, std::size_t,
                   std::optional<std::vector<std::size_t>::const_iterator>>,
        std::vector<std::tuple<
            double, std::size_t, std::size_t,
            std::optional<std::vector<std::size_t>::const_iterator>>>,
        std::greater<>>
        queue{};
    std::vector residueSetX = freeSources;
    std::vector residueSetY(sizeY, false);
    for (std::size_t x = 0; x < sizeX; ++x) {
      if (residueSetX[x]) {
        quantitiesX[x] = 0.0;
        const auto listIt = list[x].cbegin();
        const auto y = *listIt;
        queue.emplace(quantitiesX[x] + *costMatrix[x][y] + potentialsX[x] -
                          maxPotential,
                      x, y, listIt);
      }
    }
    std::size_t x = 0;
    std::size_t y = 0;
    while (true) {
      // select regular item from queue
      bool special = false;
      do {
        if (queue.empty()) {
          throw std::invalid_argument("No full matching exists.");
        }
        const auto& itm = queue.top();
        auto optIt = std::get<3>(itm);
        special = optIt.has_value();
        x = std::get<1>(itm);
        y = std::get<2>(itm);
        queue.pop();
        if (special) {
          if (list[x].back() != y) {
            const auto w = *(++(*optIt));
            queue.emplace(quantitiesX[x] + *costMatrix[x][w] + potentialsX[x] -
                              maxPotential,
                          x, w, *optIt);
          }
          queue.emplace(quantitiesX[x] + *costMatrix[x][y] + potentialsX[x] -
                            potentialsY[y],
                        x, y, std::nullopt);
        }
      } while (special || invMatching[y] == x);
      // select regular item from queue - done
      if (!residueSetY[y]) {
        pathSetY[y] = x;
        residueSetY[y] = true;
        quantitiesY[y] = quantitiesX[x] + *costMatrix[x][y] + potentialsX[x] -
                         potentialsY[y];
        if (freeDestinations[y]) {
          break;
        }
        const auto v = *invMatching[y];
        pathSetX[v] = y;
        residueSetX[v] = true;
        quantitiesX[v] = quantitiesY[y];
        const auto itW = list[v].cbegin();
        const auto w = *itW;
        queue.emplace(quantitiesX[v] + *costMatrix[v][w] + potentialsX[v] -
                          maxPotential,
                      v, w, itW);
      }
    }
    // reset maxPotential and update quantities and potentials
    // afterward maxPotential will have the correct value again
    maxPotential = std::numeric_limits<double>::min();
    for (std::size_t v = 0; v < sizeY; ++v) {
      if (!residueSetY[v]) {
        quantitiesY[v] = quantitiesY[y];
      }
      potentialsY[v] += quantitiesY[v];
      maxPotential = std::max(potentialsY[v], maxPotential);
    }
    for (std::size_t v = 0; v < sizeX; ++v) {
      if (!residueSetX[v]) {
        quantitiesX[v] = quantitiesY[y];
      }
      potentialsX[v] += quantitiesX[v];
      maxPotential = std::max(potentialsX[v], maxPotential);
    }
    freeDestinations[y] = false;
    ++sizeMatching;
    while (true) {
      x = pathSetY[y];
      invMatching[y] = x;
      if (freeSources[x]) {
        freeSources[x] = false;
        break;
      }
      y = pathSetX[x];
    }
  }
  std::vector<std::size_t> matching(sizeX, 0);
  for (std::size_t y = 0; y < sizeY; ++y) {
    if (const auto optX = invMatching[y]) {
      matching[*optX] = y;
    }
  }
  return matching;
}
auto VertexMatchingPlacer::computeMovementCostBetweenPlacements(
    const Placement& placementBefore, const Placement& placementAfter) const
    -> double {
  double cost = 0;
  std::unordered_map<std::pair<size_t, size_t>, double>
      movementParallelMovement;

  for (std::size_t q = 0; q < placementBefore.size(); ++q) {
    const auto& [slm1, r1, c1] = placementBefore[q];
    const auto& [slm2, r2, c2] = placementAfter[q];
    if (&slm1.get() != &slm2.get() || r1 != r2 || c1 != c2) {
      const auto y1 = architecture_.get().exactSLMLocation(slm1, r1, c1).second;
      const auto y2 = architecture_.get().exactSLMLocation(slm2, r2, c2).second;
      const double dis =
          architecture_.get().distance(slm1, r1, c1, slm2, r2, c2);
      if (const auto& [it, inserted] =
              movementParallelMovement.try_emplace(std::pair{y1, y2}, dis);
          !inserted) {
        it->second = std::max(it->second, dis);
      }
    }
  }
  for (const auto& [_, value] : movementParallelMovement) {
    cost += std::sqrt(value);
  }
  return cost;
}

auto VertexMatchingPlacer::placeGatesInEntanglementZone(
    const Placement& previousQubitPlacement,
    const TwoQubitGateLayer& gates) const -> Placement {
  const auto& arch = architecture_.get();
  auto [placement, occupied, moving] =
      GatePlacement(arch, previousQubitPlacement, gates);
  for (auto& [left, right] : moving) {
    const auto x = [&](const auto q) {
      const auto& [slm, row, col] = previousQubitPlacement[q];
      return arch.exactSLMLocation(slm, row, col).first;
    };
    if (x(left) >= x(right)) {
      std::swap(left, right);
    }
  }

  SiteMap<size_t> indices;
  std::vector<Site> pairs;
  std::vector<std::vector<std::optional<double>>> costs;
  costs.reserve(moving.size());
  const PlacementWindow window{.minWidth = config_.windowSize,
                               .enabled = config_.useWindow};
  for (const auto& [left, right] : moving) {
    const auto& [first, r1, c1] = previousQubitPlacement[left];
    const auto& [second, r2, c2] = previousQubitPlacement[right];
    const auto& nearest =
        arch.nearestEntanglementSite(first, r1, c1, second, r2, c2);
    const auto sameRow = arch.exactSLMLocation(first, r1, c1).second ==
                         arch.exactSLMLocation(second, r2, c2).second;
    auto& costsForGate = costs.emplace_back(pairs.size());
    window.visit(arch, nearest, occupied, moving.size(), [&](const Site& site) {
      const auto& [slm, row, col] = site;
      const auto& zone = *slm.get().entanglementZone_;
      // Address each pair by its left trap, regardless of which trap was
      // nearer.
      const bool frontLeft =
          zone.front().location.first < zone.back().location.first;
      const auto& leftSLM = frontLeft ? zone.front() : zone.back();
      const auto& rightSLM = frontLeft ? zone.back() : zone.front();
      const Site target{leftSLM, row, col};
      const auto [it, added] = indices.try_emplace(target, pairs.size());
      if (added) {
        pairs.push_back(target);
        costsForGate.emplace_back();
      }
      const auto d1 = arch.distance(first, r1, c1, leftSLM, row, col);
      const auto d2 = arch.distance(second, r2, c2, rightSLM, row, col);
      costsForGate[it->second] =
          sameRow ? std::sqrt(std::max(d1, d2)) : std::sqrt(d1) + std::sqrt(d2);
    });
  }
  for (auto& row : costs) {
    row.resize(pairs.size());
  }
  const auto matching = minimumWeightFullBipartiteMatching(costs);
  for (size_t i = 0; i < matching.size(); ++i) {
    const auto& [left, right] = moving[i];
    placement[left] = pairs[matching[i]];
    const auto& [slm, row, col] = placement[left];
    placement[right] = arch.otherEntanglementSite(slm, row, col);
  }
  return placement;
}

auto VertexMatchingPlacer::placeAtomsInStorageZone(
    const Placement& initialPlacement, const Placement& previousGatePlacement,
    const std::unordered_set<qc::Qubit>& reuseQubits,
    const TwoQubitGateLayer& nextTwoQubitGates) const -> Placement {
  const auto& arch = architecture_.get();
  SiteSet occupied;
  occupied.reserve(previousGatePlacement.size());
  const auto keep = atomsWithoutStorage(arch, previousGatePlacement,
                                        reuseQubits, nextTwoQubitGates);
  std::vector<qc::Qubit> returning;
  for (qc::Qubit q = 0; q < previousGatePlacement.size(); ++q) {
    const auto& site = previousGatePlacement[q];
    if (std::get<0>(site).get().isStorage()) {
      occupied.insert(site);
    } else if (!reuseQubits.contains(q) && !keep.contains(q)) {
      returning.push_back(q);
    }
  }

  // Give every atom enough storage candidates for a full matching, even
  // when its initial site was in an entanglement zone.
  SiteMap<size_t> indices;
  std::vector<Site> sites;
  const auto addVacancy = [&](const Site& site) {
    if (!occupied.contains(site) &&
        indices.try_emplace(site, sites.size()).second) {
      sites.push_back(site);
    }
  };
  for (const auto& site : initialPlacement) {
    if (std::get<0>(site).get().isStorage()) {
      addVacancy(site);
    }
  }
  for (const auto& slm : arch.storageZones) {
    for (const auto site : slm->sites()) {
      if (sites.size() >= returning.size()) {
        break;
      }
      addVacancy(site);
    }
  }
  const auto nVacant = sites.size();

  // A qubit has at most one partner in the next layer.
  std::unordered_map<qc::Qubit, qc::Qubit> partners;
  for (const auto& [a, b] : nextTwoQubitGates) {
    if (!reuseQubits.contains(a) && !reuseQubits.contains(b)) {
      partners.emplace(a, b);
      partners.emplace(b, a);
    }
  }

  std::vector<std::vector<std::optional<double>>> costs;
  costs.reserve(returning.size());
  for (const auto q : returning) {
    const auto& [gateSLM, gateRow, gateCol] = previousGatePlacement[q];
    const auto gateY = arch.exactSLMLocation(gateSLM, gateRow, gateCol).second;

    // Combine the initial site, the next partner's site and the region
    // around the nearest storage site into one search box per array.
    struct Bounds {
      size_t top;
      size_t bottom;
      size_t left;
      size_t right;
    };
    SLMMap<Bounds> boxes;
    const auto include = [&](const Site& site, size_t radius) {
      const auto& [slm, row, col] = site;
      auto [it, inserted] = boxes.try_emplace(slm, Bounds{row, row, col, col});
      auto& box = it->second;
      if (inserted && radius == 0) {
        if (gateY < arch.exactSLMLocation(slm, row, col).second) {
          box.top = 0;
        } else {
          box.bottom = slm.get().nRows - 1;
        }
      }
      box.top = std::min(box.top, row - std::min(row, radius));
      box.bottom = std::max(box.bottom, row + radius);
      box.left = std::min(box.left, col - std::min(col, radius));
      box.right = std::max(box.right, col + radius);
    };
    if (std::get<0>(initialPlacement[q]).get().isStorage()) {
      include(initialPlacement[q], 0);
    }
    const Site* partner = nullptr;
    if (const auto it = partners.find(q); it != partners.end()) {
      const auto& site = previousGatePlacement[it->second];
      const auto& [slm, row, col] = site;
      if (slm.get().isStorage()) {
        partner = &site;
        include(site, 0);
      } else {
        include(arch.nearestStorageSite(slm, row, col), 0);
      }
    }
    include(arch.nearestStorageSite(gateSLM, gateRow, gateCol), 3);

    const auto costOf = [&](const Site& site) {
      const auto& [slm, row, col] = site;
      auto cost =
          std::sqrt(arch.distance(gateSLM, gateRow, gateCol, slm, row, col));
      // A partner still in the entanglement zone adds the same cost to
      // every candidate and cannot affect the matching.
      if (partner != nullptr) {
        const auto& [otherSLM, otherRow, otherCol] = *partner;
        cost += 0.1 * arch.nearestEntanglementSiteDistance(
                          slm, row, col, otherSLM, otherRow, otherCol);
      }
      return cost;
    };
    auto& rowCosts = costs.emplace_back(sites.size());
    for (size_t i = 0; i < nVacant; ++i) {
      rowCosts[i] = costOf(sites[i]);
    }
    for (const auto& [slm, box] : boxes) {
      // Include a one-site margin on each side.
      const auto bottom = std::min(box.bottom + 2, slm.get().nRows);
      const auto right = std::min(box.right + 2, slm.get().nCols);
      for (auto r = box.top == 0 ? 0 : box.top - 1; r < bottom; ++r) {
        for (auto c = box.left == 0 ? 0 : box.left - 1; c < right; ++c) {
          const Site site{slm, r, c};
          if (occupied.contains(site)) {
            continue;
          }
          const auto [it, added] = indices.try_emplace(site, sites.size());
          if (added) {
            sites.push_back(site);
            rowCosts.emplace_back();
          }
          if (it->second >= nVacant) {
            rowCosts[it->second] = costOf(site);
          }
        }
      }
    }
  }
  for (auto& row : costs) {
    row.resize(sites.size());
  }
  const auto matching = minimumWeightFullBipartiteMatching(costs);
  auto placement = previousGatePlacement;
  for (size_t i = 0; i < matching.size(); ++i) {
    placement[returning[i]] = sites[matching[i]];
  }
  return placement;
}

VertexMatchingPlacer::VertexMatchingPlacer(const Architecture& architecture,
                                           const Config& config)
    : architecture_(architecture), config_(config) {}
auto VertexMatchingPlacer::place(
    Placement initialPlacement,
    const std::vector<TwoQubitGateLayer>& twoQubitGateLayers,
    const std::vector<std::unordered_set<qc::Qubit>>& reuseQubits)
    -> std::vector<Placement> {
  std::vector<Placement> placement;
  placement.reserve((2 * twoQubitGateLayers.size()) + 1);
  placement.emplace_back(std::move(initialPlacement));
  if (twoQubitGateLayers.empty()) {
    return placement;
  }
  placement.push_back(placeGatesInEntanglementZone(placement.front(),
                                                   twoQubitGateLayers.front()));

  SiteSet fixedSites;
  if (!config_.dynamicPlacement) {
    fixedSites.insert(placement.front().begin(), placement.front().end());
  }
  const auto store = [&](const std::unordered_set<qc::Qubit>& reuse,
                         const TwoQubitGateLayer& next) {
    if (config_.dynamicPlacement) {
      return placeAtomsInStorageZone(placement.front(), placement.back(), reuse,
                                     next);
    }
    auto storage = placement.front();
    for (const auto q : reuse) {
      const auto& site = placement.back()[q];
      if (!fixedSites.contains(site)) {
        storage[q] = site;
      }
    }
    return storage;
  };
  const auto fidelity = [&](const Placement& storage, const Placement& gates) {
    const auto cost =
        computeMovementCostBetweenPlacements(placement.back(), storage) +
        computeMovementCostBetweenPlacements(storage, gates);
    return std::pow(1 - cost / 1.5e6, placement.front().size());
  };
  for (size_t layer = 1; layer < twoQubitGateLayers.size(); ++layer) {
    const auto& next = twoQubitGateLayers[layer];
    auto storage = store({}, next);
    auto gates = placeGatesInEntanglementZone(storage, next);
    if (const auto& reuse = reuseQubits[layer - 1]; !reuse.empty()) {
      auto reusedStorage = store(reuse, next);
      auto reusedGates = placeGatesInEntanglementZone(reusedStorage, next);
      if (fidelity(reusedStorage, reusedGates) >=
          costAtomTransfer_ * fidelity(storage, gates)) {
        storage = std::move(reusedStorage);
        gates = std::move(reusedGates);
      }
    }
    placement.push_back(std::move(storage));
    placement.push_back(std::move(gates));
  }
  placement.push_back(store({}, {}));
  return placement;
}
} // namespace na::zoned
