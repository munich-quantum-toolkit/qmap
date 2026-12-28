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

#include "ir/Definitions.hpp"
#include "na/zoned/Architecture.hpp"
#include "na/zoned/Types.hpp"
#include "na/zoned/layout_synthesizer/placer/PlacerBase.hpp"

#include <cstddef>
#include <functional>
#include <unordered_set>
#include <utility>
#include <vector>

namespace na::zoned {
/**
 * Class to find a qubit layout based on vertex matching of a weighted
 * bipartite graph
 */
class VertexMatchingPlacer : public PlacerBase {
  friend class
      VertexMatchingPlacerTest_MinimumWeightFullBipartiteMatching1_Test;
  friend class
      VertexMatchingPlacerTest_MinimumWeightFullBipartiteMatching2_Test;
  friend class
      VertexMatchingPlacerTest_MinimumWeightFullBipartiteMatchingExceptions_Test;
  friend class
      VertexMatchingPlacerTest_MinimumWeightFullBipartiteMatchingEmpty_Test;

  std::reference_wrapper<const Architecture> architecture_;

public:
  struct Config {

    /**
     * This flag indicates whether the placement should use a window when
     * selecting potential free sites, i.e., not all sites in a zone are
     * considered only those that are within a window centered around the
     * best candidate site for an atom.
     */
    bool useWindow = true;
    size_t windowSize = 10;

    /**
     * @brief Choose new storage sites between CZ layers.
     * @details If disabled, atoms return to their initial sites unless reused
     * for the next CZ layer.
     */
    bool dynamicPlacement = true;
    NLOHMANN_DEFINE_TYPE_INTRUSIVE_WITH_DEFAULT(Config, useWindow, windowSize,
                                                dynamicPlacement);
  };

private:
  /// The configuration of the VertexMatchingPlacer
  Config config_;

  /**
   * This is multiplied with the cost of the movement without reuse to resemble
   * the additional cost of transferring the atoms from and to the AOD trap
   */
  constexpr static double costAtomTransfer_ = 0.9999;

public:
  /**
   * Create a VertexMatchingPlacer based on the given architecture and
   * configuration
   */
  VertexMatchingPlacer(const Architecture& architecture, const Config& config);
  /// Place each gate layer using minimum-weight matching.
  [[nodiscard]] auto
  place(Placement initialPlacement,
        const std::vector<TwoQubitGateLayer>& twoQubitGateLayers,
        const std::vector<std::unordered_set<qc::Qubit>>& reuseQubits)
      -> std::vector<Placement> override;

private:
  /// Each edge gives the movement cost and the target site index.
  using Candidates = std::vector<std::pair<double, size_t>>;
  /// Find a cheapest assignment of every source to a distinct target.
  [[nodiscard]] static auto
  minimumWeightFullBipartiteMatching(std::vector<Candidates> costs,
                                     size_t targets) -> std::vector<size_t>;
  /**
   * Calculates the cost of rearranging atoms from one placement to the next.
   * @details This function is used to evaluate whether the option with or
   * without reuse is the more cost effective one.
   *
   * @param placementBefore The placement before the movement
   * @param placementAfter The placement after the movement
   * @return The cost of the movement
   */
  [[nodiscard]] auto
  computeMovementCostBetweenPlacements(const Placement& placementBefore,
                                       const Placement& placementAfter) const
      -> double;

  /// Keep reused atoms in place and match the other gates to free pairs.
  [[nodiscard]] auto
  placeGatesInEntanglementZone(const Placement& previousQubitPlacement,
                               const TwoQubitGateLayer& gates) const
      -> Placement;

  /// Generate qubit mapping based on minimum weight matching.
  auto placeAtomsInStorageZone(const Placement& initialPlacement,
                               const Placement& previousGatePlacement,
                               const std::unordered_set<qc::Qubit>& reuseQubits,
                               const TwoQubitGateLayer& nextTwoQubitGates) const
      -> Placement;
};
} // namespace na::zoned
