/*
 * Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
 * Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
 * All rights reserved.
 *
 * SPDX-License-Identifier: MIT
 *
 * Licensed under the MIT License
 */

#include "LayerPlacement.hpp"

#include "ir/Definitions.hpp"
#include "na/zoned/Architecture.hpp"
#include "na/zoned/Types.hpp"

#include <algorithm>
#include <cstddef>
#include <stdexcept>
#include <tuple>
#include <unordered_set>
#include <vector>

namespace na::zoned {
void reassignCZTrapPairs(const Architecture& arch,
                         const TwoQubitGateLayer& gates, Placement& placement) {
  if (gates.size() < 2) {
    return;
  }
  const auto radius = arch.playback.interaction;
  // On a single grid of horizontal pairs, check the gaps between rows
  // and columns once for the whole layer.
  if (arch.entanglementZones.size() == 1) {
    const auto& [a, b] = *arch.entanglementZones.front();
    const auto [dx, dy] = a.siteSeparation;
    if (a.siteSeparation == b.siteSeparation &&
        a.location.second == b.location.second &&
        static_cast<double>(dy) > radius &&
        static_cast<double>(dx) - arch.distance(a, 0, 0, b, 0, 0) > radius) {
      return;
    }
  }

  Placement occupied;
  occupied.reserve(2 * gates.size());
  const auto conflicts = [&](const Site& site) {
    const auto& [slm, row, col] = site;
    return std::ranges::any_of(occupied, [&](const Site& other) {
      const auto& [array, r, c] = other;
      return arch.distance(slm, row, col, array, r, c) <= radius;
    });
  };
  const auto reserve = [&](const Site& first, const Site& second) {
    if (conflicts(first) || conflicts(second)) {
      return false;
    }
    occupied.push_back(first);
    occupied.push_back(second);
    return true;
  };

  // Keep the placer's choices wherever possible, including reused atoms.
  TwoQubitGateLayer displaced;
  for (const auto& gate : gates) {
    if (!reserve(placement[gate[0]], placement[gate[1]])) {
      displaced.push_back(gate);
    }
  }
  if (displaced.empty()) {
    return;
  }
  const auto place = [&](const TwoQubitGateLayer& pending) {
    auto next = occupied.size();
    for (const auto& zone : arch.entanglementZones) {
      for (const auto& [slm, row, col] : zone->front().sites()) {
        if (reserve({slm, row, col}, {zone->back(), row, col}) &&
            occupied.size() == 2 * gates.size()) {
          for (const auto& [a, b] : pending) {
            placement[a] = occupied[next++];
            placement[b] = occupied[next++];
          }
          return true;
        }
      }
    }
    return false;
  };
  // A central pair can block both ends of a row. Retry from the edge.
  if (!place(displaced)) {
    occupied.clear();
    place(gates);
  }
}

GatePlacement::GatePlacement(const Architecture& arch,
                             const Placement& previous,
                             const TwoQubitGateLayer& gates)
    : sites(previous) {
  std::vector<bool> active(sites.size());
  for (const auto& gate : gates) {
    active[gate[0]] = active[gate[1]] = true;
    const auto anchor = std::ranges::find_if(gate, [&](const auto q) {
      return std::get<0>(previous[q]).get().isEntanglement() &&
             !reserved.contains(previous[q]);
    });
    if (anchor == gate.end()) {
      unplaced.push_back(gate);
      continue;
    }
    const auto& [slm, row, col] = previous[*anchor];
    const auto partner = gate[0] == *anchor ? gate[1] : gate[0];
    sites[partner] = arch.otherEntanglementSite(slm, row, col);
    reserved.insert(previous[*anchor]);
    reserved.insert(sites[partner]);
  }

  // At a global CZ, all idle atoms must be in storage. Active atoms vacate
  // their storage traps, which can then hold displaced partners or spectators.
  std::vector<qc::Qubit> spectators;
  for (qc::Qubit q = 0; q < sites.size(); ++q) {
    if (!active[q] && std::get<0>(previous[q]).get().isEntanglement()) {
      spectators.push_back(q);
    }
  }
  if (spectators.empty()) {
    return;
  }
  const SiteSet occupied(previous.begin(), previous.end());
  const auto park = [&](const Site& site) {
    sites[spectators.back()] = site;
    spectators.pop_back();
    return spectators.empty();
  };
  for (const auto& slm : arch.storageZones) {
    for (const auto site : slm->sites()) {
      if (!occupied.contains(site) && park(site)) {
        return;
      }
    }
  }
  for (const auto& gate : gates) {
    for (const auto q : gate) {
      if (std::get<0>(previous[q]).get().isStorage() && park(previous[q])) {
        return;
      }
    }
  }
  throw std::invalid_argument(
      "Too few storage traps for the idle atoms in a CZ layer.");
}

auto selectAtomsToKeepInEntanglementZone(
    const Architecture& arch, const Placement& sites,
    const std::unordered_set<qc::Qubit>& reuse, const TwoQubitGateLayer& next)
    -> std::unordered_set<qc::Qubit> {
  const auto capacity = arch.getStorageCapacity();
  std::unordered_set<qc::Qubit> keep;
  if (sites.size() <= capacity) {
    return keep;
  }
  const auto needed = sites.size() - capacity;
  const auto consider = [&](qc::Qubit q) {
    if (keep.size() < needed && std::get<0>(sites[q]).get().isEntanglement()) {
      keep.insert(q);
    }
  };
  for (const auto q : reuse) {
    consider(q);
  }
  for (const auto& gate : next) {
    for (const auto q : gate) {
      consider(q);
    }
  }
  for (qc::Qubit q = 0; q < sites.size() && keep.size() < needed; ++q) {
    consider(q);
  }
  return keep;
}
} // namespace na::zoned
