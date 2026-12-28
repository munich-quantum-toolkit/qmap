/*
 * Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
 * Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
 * All rights reserved.
 *
 * SPDX-License-Identifier: MIT
 *
 * Licensed under the MIT License
 */

#include "na/zoned/layout_synthesizer/router/IndependentSetRouter.hpp"

#include "ir/Definitions.hpp"
#include "na/zoned/Architecture.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <compare>
#include <cstddef>
#include <functional>
#include <limits>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace na::zoned {
namespace {
struct Movement {
  size_t x;
  size_t y;
  size_t targetX;
  size_t targetY;
  double distance;

  /// Strict moves preserve both the order and alignment of the atoms.
  [[nodiscard]] auto compatible(const Movement& other) const -> bool {
    return (x <=> other.x) == (targetX <=> other.targetX) &&
           (y <=> other.y) == (targetY <=> other.targetY);
  }
};

/// Cubed cost of two successive moves. A negative distance subtracts time.
auto combinedCost(const double a, const double b) -> double {
  const auto x = std::cbrt(a);
  const auto y = std::cbrt(b);
  return a + b + 3.0 * x * y * (x + y);
}

constexpr auto incompatible = std::numeric_limits<double>::infinity();

/// Extra cost of moving an atom with a group, in cubed time units.
auto mergeCost(const Movement& move, const std::vector<qc::Qubit>& group,
               const std::vector<Movement>& moves) -> double {
  const auto crossing = [](size_t a, size_t b, size_t toA, size_t toB) {
    const auto separation = [](size_t i, size_t j) {
      return static_cast<double>(i > j ? i - j : j - i);
    };
    return (a < b) == (toA < toB) ? 0.0
                                  : separation(a, b) + separation(toA, toB);
  };
  double offset = 0;
  double longest = 0;
  for (const auto atom : group) {
    const auto& other = moves[atom];
    // Offsets can reverse the order of atoms but cannot split or join a beam.
    if ((move.x == other.x) != (move.targetX == other.targetX) ||
        (move.y == other.y) != (move.targetY == other.targetY)) {
      return incompatible;
    }
    const auto dx = crossing(move.x, other.x, move.targetX, other.targetX);
    const auto dy = crossing(move.y, other.y, move.targetY, other.targetY);
    offset =
        std::max(offset, dx > 0 && dy > 0 ? combinedCost(dx, dy) : dx + dy);
    longest = std::max(longest, other.distance);
  }
  if (move.distance <= longest) {
    return offset;
  }
  const auto extra = combinedCost(move.distance, -longest);
  return offset == 0 ? extra : combinedCost(extra, offset);
}

auto mergeGroups(Routing& groups, const std::vector<Movement>& moves,
                 double preferSplit) -> void {
  // Try to dissolve shorter groups first. Commit a split only if every
  // atom has a destination and the extra time is below the threshold.
  for (auto i = groups.size(); i-- > 0;) {
    const auto& group = groups[i];
    std::unordered_map<qc::Qubit, size_t> destinations;
    double longest = 0;
    double total = 0;
    double totalCubed = 0;
    for (const auto atom : group) {
      auto best = incompatible;
      for (auto j = groups.size(); j-- > 0;) {
        if (j == i) {
          continue;
        }
        const auto cost = mergeCost(moves[atom], groups[j], moves);
        if (cost < best) {
          destinations.insert_or_assign(atom, j);
          best = cost;
          if (best == 0) {
            break;
          }
        }
      }
      if (best == incompatible) {
        break;
      }
      longest = std::max(longest, moves[atom].distance);
      const auto time = std::cbrt(best);
      // Keep the cube for the threshold comparison, including exact ties.
      totalCubed = best + totalCubed + 3 * time * total * (time + total);
      total += time;
    }
    if (destinations.size() == group.size() &&
        longest > preferSplit * totalCubed) {
      for (const auto& [atom, j] : destinations) {
        groups[j].push_back(atom);
      }
      groups.erase(groups.begin() + static_cast<std::ptrdiff_t>(i));
    }
  }
}
} // namespace

auto IndependentSetRouter::route(const std::vector<Placement>& placement) const
    -> std::vector<Routing> {
  std::vector<Routing> routing;
  const auto& arch = architecture_.get();
  std::vector<Movement> moves;
  std::vector<std::pair<double, qc::Qubit>> order;
  for (size_t i = 1; i < placement.size(); ++i) {
    const auto& start = placement[i - 1];
    const auto& target = placement[i];
    assert(start.size() == target.size());
    moves.resize(start.size());
    order.clear();
    for (qc::Qubit atom = 0; atom < start.size(); ++atom) {
      const auto& [from, r1, c1] = start[atom];
      const auto& [to, r2, c2] = target[atom];
      if (&from.get() == &to.get() && r1 == r2 && c1 == c2) {
        continue;
      }
      const auto [x, y] = arch.exactSLMLocation(from, r1, c1);
      const auto [tx, ty] = arch.exactSLMLocation(to, r2, c2);
      const auto distance = arch.distance(from, r1, c1, to, r2, c2);
      moves[atom] = {x, y, tx, ty, distance};
      order.emplace_back(distance, atom);
    }
    std::ranges::sort(order, std::greater{});
    // First fit in this order gives the same maximal independent sets as
    // repeatedly scanning the remaining moves from longest to shortest.
    auto& groups = routing.emplace_back();
    for (const auto& [_, atom] : order) {
      const auto group = std::ranges::find_if(groups, [&](const auto& members) {
        return std::ranges::all_of(members, [&](const auto other) {
          return moves[atom].compatible(moves[other]);
        });
      });
      if (group == groups.end()) {
        groups.push_back({atom});
      } else {
        group->push_back(atom);
      }
    }
    if (config_.method == Config::Method::RELAXED) {
      mergeGroups(groups, moves, config_.preferSplit);
    }
  }
  return routing;
}
} // namespace na::zoned
