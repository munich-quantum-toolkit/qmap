/*
 * Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
 * Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
 * All rights reserved.
 *
 * SPDX-License-Identifier: MIT
 *
 * Licensed under the MIT License
 */

#pragma once

#include "na/zoned/Architecture.hpp"
#include "na/zoned/Types.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <memory>
#include <tuple>
#include <utility>
#include <vector>

namespace na::zoned {
/// Search free storage traps or entanglement pairs near a preferred site.
struct PlacementWindow {
  size_t minWidth;
  double ratio = 1.0;
  double share = 1.0;
  bool enabled = true;

  /**
   * @brief Visit free sites starting with the nearest array.
   * @details With windowing enabled, expand the search to other arrays in
   * order of distance until the candidate count reaches the job count or
   * all arrays have been searched. Without windowing, visit every free site.
   */
  void visit(const Architecture& arch, const Site& nearest,
             const SiteSet& occupied, const size_t jobs,
             const auto& add) const {
    const auto& [slm, row, col] = nearest;
    const auto& array = slm.get();
    const auto arrays = array.isStorage() ? arch.storageZones.size()
                                          : arch.entanglementZones.size();
    // With several arrays, each job needs enough alternatives even if
    // all jobs prefer the same array.
    const auto minimum =
        (arrays > 1 ? std::max(1.0, share) : share) * static_cast<double>(jobs);
    size_t count = 0;
    visitArray(nearest, occupied, minimum, count, add);
    if (arrays == 1 || (enabled && count >= jobs)) {
      return;
    }
    const auto [x, y] = arch.exactSLMLocation(array, row, col);
    std::vector<std::pair<double, Site>> alternatives;
    const auto include = [&](const SLM& other) {
      const auto site = other.nearestSite(x, y);
      const auto& [target, r, c] = site;
      alternatives.emplace_back(arch.distance(array, row, col, target, r, c),
                                site);
    };
    if (array.isStorage()) {
      for (const auto& other : arch.storageZones) {
        if (other.get() != &array) {
          include(*other);
        }
      }
    } else {
      for (const auto& zone : arch.entanglementZones) {
        if (zone.get() != array.entanglementZone_) {
          include(zone->front());
        }
      }
    }
    std::ranges::sort(alternatives, {}, &std::pair<double, Site>::first);
    for (const auto& [_, site] : alternatives) {
      visitArray(site, occupied, minimum, count, add);
      if (enabled && count >= jobs) {
        break;
      }
    }
  }

private:
  // Visit each free site once, stopping at the array boundary.
  void visitArray(const Site& center, const SiteSet& occupied, double minimum,
                  size_t& count, const auto& add) const {
    const auto& [slm, row, col] = center;
    const auto visit = [&](size_t top, size_t bottom, size_t left,
                           size_t right) {
      for (size_t r = top; r < bottom; ++r) {
        for (size_t c = left; c < right; ++c) {
          if (!occupied.contains(std::tie(slm, r, c))) {
            add(Site{slm, r, c});
            ++count;
          }
        }
      }
    };
    const auto rows = slm.get().nRows;
    const auto cols = slm.get().nCols;
    if (!enabled) {
      visit(0, rows, 0, cols);
      return;
    }
    const size_t step = slm.get().isStorage() ? 2 : 1;
    auto width = minWidth;
    auto height = static_cast<size_t>(
        std::min(std::round(ratio * static_cast<double>(width)),
                 2.0 * static_cast<double>(rows)));
    const auto bounds = [](size_t index, size_t extent, size_t limit) {
      const auto radius = extent / 2;
      return std::pair{index - std::min(index, radius),
                       std::min(index + radius + 1, limit)};
    };
    auto [top, bottom] = bounds(row, height, rows);
    auto [left, right] = bounds(col, width, cols);
    visit(top, bottom, left, right);
    while (static_cast<double>(count) < minimum &&
           (top != 0 || bottom != rows || left != 0 || right != cols)) {
      if (left == 0 && right == cols) {
        height += 2;
      } else if (top == 0 && bottom == rows) {
        width += 2;
      } else if (ratio < 1.0) {
        width += step;
        height =
            static_cast<size_t>(std::round(ratio * static_cast<double>(width)));
      } else {
        height += step;
        width = static_cast<size_t>(
            std::round(static_cast<double>(height) / ratio));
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
};
} // namespace na::zoned
