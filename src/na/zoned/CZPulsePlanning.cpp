/*
 * Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
 * Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
 * All rights reserved.
 *
 * SPDX-License-Identifier: MIT
 *
 * Licensed under the MIT License
 */

#include "na/zoned/CZPulsePlanning.hpp"

#include "na/zoned/Architecture.hpp"
#include "na/zoned/Types.hpp"

#include <algorithm>
#include <cstddef>
#include <ranges>
#include <span>
#include <stdexcept>
#include <tuple>
#include <utility>
#include <vector>

namespace na::zoned {
namespace {
auto areIndependentPairs(const Architecture& arch) -> bool {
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

/**
 * @brief Select independent trap pairs for one global CZ pulse.
 * @details Both traps of each new pair must lie outside the interaction
 * radius of all previously selected traps, including those on other arrays.
 */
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

  /**
   * @brief Scan the arrays by row, then by column if needed.
   * @details Both scans start with the same reserved pairs. If neither scan
   * fits all gates, only those pairs remain reserved.
   * @param gates The number of CZ gates to fit in the pulse.
   * @param arrays The first array of each array pair in scan order.
   * @return The largest number of gates that either scan could fit.
   */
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

  /**
   * @brief Retry placement from the initial sites of the active atoms.
   * @details Two idle atoms can occupy both traps of a pair. Reserve pairs
   * for active atoms first, then fill the gaps.
   * @param gates The CZ gates in the current layer.
   * @return True if the retry placed all gates in one pulse.
   */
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

void splitCZLayers(const Architecture& arch, const Placement& initial,
                   DecompositionResult& layers) {
  auto& [single, cz] = layers;
  if (cz.empty() || areIndependentPairs(arch)) {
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
  layers = std::move(result);
}

void reassignCZTrapPairs(const Architecture& arch, const Placement& initial,
                         const TwoQubitGateLayer& gates, Placement& sites) {
  if (gates.size() < 2 || areIndependentPairs(arch)) {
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
} // namespace na::zoned
