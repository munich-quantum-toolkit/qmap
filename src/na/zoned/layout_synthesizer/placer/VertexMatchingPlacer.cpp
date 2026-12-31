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

#include "LayerPlacement.hpp"
#include "PlacementWindow.hpp"
#include "ir/Definitions.hpp"
#include "na/zoned/Architecture.hpp"
#include "na/zoned/CZPulsePlanning.hpp"
#include "na/zoned/Types.hpp"

#include <algorithm>
#include <cmath>
#include <compare>
#include <cstddef>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace na::zoned {
auto VertexMatchingPlacer::minimumWeightFullBipartiteMatching(
    std::vector<Candidates> costs, const size_t sizeY) -> std::vector<size_t> {
  const auto sizeX = costs.size();
  if (sizeX > sizeY) {
    throw std::invalid_argument(
        "A full matching needs at least as many columns as rows.");
  }
  // Pop candidates in order of cost. The sorted tail of each row stays
  // available for the next augmenting path.
  std::vector<size_t> pending;
  pending.reserve(sizeX);
  for (auto& row : costs) {
    if (std::ranges::any_of(
            row, [sizeY](const auto& edge) { return edge.second >= sizeY; })) {
      throw std::invalid_argument("Matching target out of range.");
    }
    std::ranges::make_heap(row, std::greater{});
    pending.push_back(row.size());
  }
  // An unmatched vertex points one past the opposite side.
  std::vector matching(sizeX, sizeY);
  std::vector invMatching(sizeY, sizeX);
  constexpr auto unseen = std::numeric_limits<double>::infinity();
  std::vector<double> distance(sizeX + 1);
  std::vector<double> potentialsX(sizeX);
  std::vector<double> potentialsY(sizeY);
  double maxTargetPotential = 0.0;
  // A matched target leads straight to its source. All free targets
  // lead to a single sink, so only one incoming edge per source is needed.
  struct Edge {
    double cost;
    size_t source;
    size_t target;
    auto operator<=>(const Edge&) const = default;
  };
  std::vector<Edge> best(sizeX + 1);
  std::vector<size_t> open;
  const auto& sink = best.back();
  for (size_t matched = 0; matched < sizeX; ++matched) {
    std::ranges::fill(distance, unseen);
    std::ranges::fill(best, Edge{unseen, sizeX, sizeY});
    open.assign(1, sizeX);
    const auto visit = [&](size_t x, double dist) {
      distance[x] = dist;
      auto& row = costs[x];
      for (size_t i = row.size(); i > 0; --i) {
        if (i == pending[x]) {
          std::ranges::pop_heap(std::span(row).first(i), std::greater{});
          --pending[x];
        }
        const auto [weight, y] = row[i - 1];
        const auto value = dist + weight + potentialsX[x];
        // Even the largest target potential cannot make later edges cheaper.
        if (value - maxTargetPotential > sink.cost) {
          break;
        }
        const auto next = invMatching[y];
        const Edge edge{value - potentialsY[y], x, y};
        if (edge.cost <= sink.cost && distance[next] == unseen &&
            edge < best[next]) {
          if (next != sizeX && best[next].cost == unseen) {
            open.push_back(next);
          }
          best[next] = edge;
        }
      }
    };
    for (size_t x = 0; x < sizeX; ++x) {
      if (matching[x] == sizeY) {
        visit(x, 0.0);
      }
    }
    while (true) {
      const auto next = std::ranges::min_element(
          open, {}, [&](size_t x) -> const Edge& { return best[x]; });
      const auto x = *next;
      if (x == sizeX) {
        break;
      }
      *next = open.back();
      open.pop_back();
      visit(x, best[x].cost);
    }
    if (sink.cost == unseen) {
      throw std::invalid_argument("No full matching exists.");
    }
    // A matched pair has the same distance at both ends. Cap unreached
    // distances at the shortest path to a free target.
    maxTargetPotential = 0.0;
    for (size_t v = 0; v < sizeY; ++v) {
      const auto x = invMatching[v];
      const auto delta = distance[x] == unseen ? sink.cost : distance[x];
      if (x != sizeX) {
        potentialsX[x] += delta;
      }
      potentialsY[v] += delta;
      maxTargetPotential = std::max(potentialsY[v], maxTargetPotential);
    }
    auto edge = sink;
    while (edge.target != sizeY) {
      matching[edge.source] = edge.target;
      invMatching[edge.target] = edge.source;
      edge = best[edge.source];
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
  std::vector<Candidates> costs;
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
    auto& costsForGate = costs.emplace_back();
    costsForGate.reserve(moving.size());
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
      }
      const auto d1 = arch.distance(first, r1, c1, leftSLM, row, col);
      const auto d2 = arch.distance(second, r2, c2, rightSLM, row, col);
      const auto cost =
          sameRow ? std::sqrt(std::max(d1, d2)) : std::sqrt(d1) + std::sqrt(d2);
      costsForGate.emplace_back(cost, it->second);
    });
  }
  const auto matching =
      minimumWeightFullBipartiteMatching(std::move(costs), pairs.size());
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
  // An occupied site has no matching column.
  SiteMap<std::optional<size_t>> indices;
  indices.reserve(previousGatePlacement.size());
  const auto keep = selectAtomsToKeepInEntanglementZone(
      arch, previousGatePlacement, reuseQubits, nextTwoQubitGates);
  std::vector<qc::Qubit> returning;
  for (qc::Qubit q = 0; q < previousGatePlacement.size(); ++q) {
    const auto& site = previousGatePlacement[q];
    if (std::get<0>(site).get().isStorage()) {
      indices.try_emplace(site);
    } else if (!reuseQubits.contains(q) && !keep.contains(q)) {
      returning.push_back(q);
    }
  }

  if (returning.empty()) {
    return previousGatePlacement;
  }

  // Give every atom enough storage candidates for a full matching, even
  // when its initial site was in an entanglement zone.
  std::vector<Site> sites;
  const auto addVacancy = [&](const Site& site) {
    const auto [it, added] = indices.try_emplace(site, sites.size());
    if (added) {
      sites.push_back(site);
    }
    return it->second;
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

  std::vector<Candidates> costs;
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
    auto& rowCosts = costs.emplace_back();
    rowCosts.reserve(nVacant);
    for (size_t i = 0; i < nVacant; ++i) {
      rowCosts.emplace_back(costOf(sites[i]), i);
    }
    for (const auto& [slm, box] : boxes) {
      // Include a one-site margin on each side.
      const auto bottom = std::min(box.bottom + 2, slm.get().nRows);
      const auto right = std::min(box.right + 2, slm.get().nCols);
      for (auto r = box.top == 0 ? 0 : box.top - 1; r < bottom; ++r) {
        for (auto c = box.left == 0 ? 0 : box.left - 1; c < right; ++c) {
          const Site site{slm, r, c};
          if (const auto index = addVacancy(site); index && *index >= nVacant) {
            rowCosts.emplace_back(costOf(site), *index);
          }
        }
      }
    }
  }
  const auto matching =
      minimumWeightFullBipartiteMatching(std::move(costs), sites.size());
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
  const auto placeGates = [&](const Placement& previous,
                              const TwoQubitGateLayer& gates) {
    auto sites = placeGatesInEntanglementZone(previous, gates);
    reassignCZTrapPairs(architecture_.get(), placement.front(), gates, sites);
    return sites;
  };
  placement.push_back(
      placeGates(placement.front(), twoQubitGateLayers.front()));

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
    auto gates = placeGates(storage, next);
    if (const auto& reuse = reuseQubits[layer - 1]; !reuse.empty()) {
      auto reusedStorage = store(reuse, next);
      auto reusedGates = placeGates(reusedStorage, next);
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
