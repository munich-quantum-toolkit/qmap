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
#include <ranges>
#include <span>
#include <stdexcept>
#include <tuple>
#include <unordered_set>
#include <utility>
#include <vector>

namespace na::zoned {
namespace {
auto independentPairs(const Architecture& arch) -> bool {
  const auto radius = arch.playback.interaction;
  if (arch.entanglementZones.size() != 1) {
    return false;
  }
  const auto& [a, b] = *arch.entanglementZones.front();
  const auto [dx, dy] = a.siteSeparation;
  // Subtract the offset between paired traps from each grid pitch.
  const auto gap = [](size_t pitch, size_t x, size_t y) {
    return static_cast<double>(pitch) -
           static_cast<double>(std::max(x, y) - std::min(x, y));
  };
  return a.siteSeparation == b.siteSeparation &&
         (a.nCols == 1 ||
          gap(dx, a.location.first, b.location.first) > radius) &&
         (a.nRows == 1 ||
          gap(dy, a.location.second, b.location.second) > radius);
}

// Grow a pulse one pair at a time, checking both traps against all
// previously selected traps, including those on other arrays.
struct Pulse {
  const Architecture& arch;
  const Placement& initial;
  Placement occupied{};

  auto conflicts(const Site& site) const -> bool {
    const auto& [slm, row, col] = site;
    return std::ranges::any_of(occupied, [&](const Site& other) {
      const auto& [array, r, c] = other;
      return arch.distance(slm, row, col, array, r, c) <=
             arch.playback.interaction;
    });
  }

  auto reserve(const Site& first, const Site& second) -> bool {
    if (conflicts(first) || conflicts(second)) {
      return false;
    }
    occupied.push_back(first);
    occupied.push_back(second);
    return true;
  }

  // Try both scan directions from the same fixed pairs.
  auto scan(size_t gates, const std::vector<const SLM*>& arrays) -> size_t {
    const auto fixed = occupied.size();
    size_t best = 0;
    for (const bool byColumn : {false, true}) {
      for (const auto* array : arrays) {
        const auto& [a, b] = *array->entanglementZone_;
        for (size_t i = 0; i < a.nRows * a.nCols; ++i) {
          const auto r = byColumn ? i % a.nRows : i / a.nCols;
          const auto c = byColumn ? i / a.nRows : i % a.nCols;
          if (reserve({a, r, c}, {b, r, c}) && occupied.size() == 2 * gates) {
            return gates;
          }
        }
      }
      best = std::max(best, occupied.size() / 2);
      occupied.erase(occupied.begin() + static_cast<std::ptrdiff_t>(fixed),
                     occupied.end());
    }
    return best;
  }

  auto fill(size_t gates) -> size_t {
    // Start at an edge even when the file lists a central array first.
    std::vector<const SLM*> arrays;
    for (const auto& zone : arch.entanglementZones) {
      arrays.push_back(&zone->front());
    }
    std::ranges::sort(arrays, {}, &SLM::location);
    auto best = scan(gates, arrays);
    if (best == gates) {
      return gates;
    }

    const auto fixed = occupied.size();
    auto sites = std::views::filter(initial, [](const Site& site) {
      return std::get<0>(site).get().isEntanglement();
    });
    const auto tryInitial = [&](const SiteSet& traps) {
      for (const auto& site : sites) {
        const auto& [slm, row, col] = site;
        const auto other = arch.otherEntanglementSite(slm, row, col);
        if ((traps.empty() || traps.contains(other)) && reserve(site, other) &&
            occupied.size() == 2 * gates) {
          return gates;
        }
      }
      return occupied.size() == fixed ? size_t{0} : scan(gates, arrays);
    };
    best = std::max(best, tryInitial({}));
    if (best == gates || occupied.size() == fixed) {
      return best;
    }

    // Removing lone atoms only changes the scan if we reserved one.
    const SiteSet traps(sites.begin(), sites.end());
    const auto seeds = std::span(occupied).subspan(fixed);
    if (std::ranges::all_of(
            seeds, [&](const Site& site) { return traps.contains(site); })) {
      return best;
    }
    occupied.erase(occupied.begin() + static_cast<std::ptrdiff_t>(fixed),
                   occupied.end());
    return std::max(best, tryInitial(traps));
  }

  // Even a complete pair can hold two idle atoms. Retry with only the
  // current layer's operands before filling the gaps.
  auto fitActive(const TwoQubitGateLayer& gates) -> bool {
    if (2 * gates.size() == initial.size()) {
      return false;
    }
    occupied.clear();
    for (const auto q : gates | std::views::join) {
      const auto& [slm, row, col] = initial[q];
      if (slm.get().isEntanglement() &&
          reserve(initial[q], arch.otherEntanglementSite(slm, row, col)) &&
          occupied.size() == 2 * gates.size()) {
        return true;
      }
    }
    return !occupied.empty() && fill(gates.size()) == gates.size();
  }
};
} // namespace

void DecompositionResult::splitCZLayers(const Architecture& arch,
                                        const Placement& initial) {
  auto& [single, cz] = *this;
  if (cz.empty() || independentPairs(arch)) {
    return;
  }
  const auto width =
      std::ranges::max_element(cz, {}, &TwoQubitGateLayer::size)->size();
  if (width < 2) {
    return;
  }
  const auto capacity = Pulse{arch, initial}.fill(width);
  if (capacity == 0) {
    throw std::invalid_argument("No trap pair available for CZ gates.");
  }
  if (capacity >= width) {
    return;
  }

  DecompositionResult result;
  for (size_t i = 0; i < cz.size(); ++i) {
    result.singleQubitLayers.push_back(std::move(single[i]));
    auto& gates = cz[i];
    if (gates.size() <= capacity || Pulse{arch, initial}.fitActive(gates)) {
      result.twoQubitLayers.push_back(std::move(gates));
      continue;
    }
    // Balance the pulses to minimize the peak number of idle atoms.
    std::span remaining(gates);
    for (auto count = 1 + (gates.size() - 1) / capacity; count > 0; --count) {
      const auto part = remaining.first(remaining.size() / count);
      result.twoQubitLayers.emplace_back(part.begin(), part.end());
      remaining = remaining.subspan(part.size());
      if (!remaining.empty()) {
        result.singleQubitLayers.emplace_back();
      }
    }
  }
  result.singleQubitLayers.push_back(std::move(single.back()));
  *this = std::move(result);
}

void reassignCZTrapPairs(const Architecture& arch, const Placement& initial,
                         const TwoQubitGateLayer& gates, Placement& sites) {
  if (gates.size() < 2 || independentPairs(arch)) {
    return;
  }
  Pulse pulse{arch, initial};
  TwoQubitGateLayer displaced;
  const auto keep = [&](bool anchoredOnly) {
    pulse.occupied.clear();
    displaced.clear();
    for (const auto& gate : gates) {
      const auto [a, b] = gate;
      if ((anchoredOnly && sites[a] != initial[a] && sites[b] != initial[b]) ||
          !pulse.reserve(sites[a], sites[b])) {
        displaced.push_back(gate);
      }
    }
    return displaced.empty() || (!pulse.occupied.empty() &&
                                 pulse.fill(gates.size()) == gates.size());
  };

  // Before reassigning the whole layer, try to leave all active atoms
  // already in entanglement traps in place.
  const auto canStay = [&](const auto q) {
    return sites[q] == initial[q] || std::get<0>(initial[q]).get().isStorage();
  };
  const bool compatible = keep(false);
  const bool anchored =
      !compatible && std::ranges::all_of(gates | std::views::join, canStay) &&
      keep(true);
  if (!compatible && !anchored) {
    pulse.occupied.clear();
    if (pulse.fill(gates.size()) < gates.size() && !pulse.fitActive(gates)) {
      throw std::invalid_argument(
          "Too few independent trap pairs for the CZ layer.");
    }
    displaced = gates;
  }
  auto next = 2 * (gates.size() - displaced.size());
  for (const auto& [a, b] : displaced) {
    // Preserve the placer's choice of array for each moving atom.
    if (anchored &&
        std::get<0>(sites[a]) == std::get<0>(pulse.occupied[next + 1])) {
      std::swap(pulse.occupied[next], pulse.occupied[next + 1]);
    }
    sites[a] = pulse.occupied[next++];
    sites[b] = pulse.occupied[next++];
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
