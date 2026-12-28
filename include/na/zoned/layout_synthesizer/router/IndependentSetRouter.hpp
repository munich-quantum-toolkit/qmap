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
#include "na/zoned/layout_synthesizer/router/RouterBase.hpp"

#include <cstdint>
#include <functional>
#include <nlohmann/json.hpp>
#include <vector>

namespace na::zoned {

/**
 * This class implements a Router for the zoned neutral atom compiler that forms
 * groups of parallel movements by calculating a maximal independent set.
 */
class IndependentSetRouter : public RouterBase {
  std::reference_wrapper<const Architecture> architecture_;

public:
  /// The configuration of the IndependentSetRouter
  struct Config {
    /// The routing method.
    enum class Method : uint8_t {
      /**
       * Use strict routing, i.e., the relative order of atoms must be
       * maintained throughout a movement.
       */
      STRICT,
      /**
       * Use relaxed routing, i.e., the relative order of atoms may change
       * throughout a movement by applying offsets during pick-up and drop-off.
       */
      RELAXED
    };
    Method method = Method::RELAXED;
    /**
     * @brief Threshold factor for group merging decisions during routing.
     * @details First, a strict routing is computed resulting in a set of
     * rearrangement groups. Afterward, some of those are merged with existing
     * groups based on the relaxed constraints. Higher values of this
     * parameter favor keeping groups separate; lower values favor merging.
     * In particular, a value of 0.0 merges all possible groups. (Default: 1.0)
     * @note This value is only relevant if the routing method RELAXED is used
     * and ignored otherwise.
     */
    double preferSplit = 1.0;
    NLOHMANN_DEFINE_TYPE_INTRUSIVE_WITH_DEFAULT(Config, method, preferSplit)
  };

private:
  /// The configuration of the independent set router
  const Config config_;

public:
  /// Create an IndependentSetRouter with the given configuration
  IndependentSetRouter(const Architecture& architecture, const Config& config)
      : architecture_(architecture), config_(config) {}
  /// Group the longest moves first. Relaxed routing may merge groups
  /// by applying offsets during pick-up and drop-off.
  [[nodiscard]] auto route(const std::vector<Placement>& placement) const
      -> std::vector<Routing> override;
};
NLOHMANN_JSON_SERIALIZE_ENUM(
    IndependentSetRouter::Config::Method,
    {
        {IndependentSetRouter::Config::Method::STRICT, "strict"},
        {IndependentSetRouter::Config::Method::RELAXED, "relaxed"},
    })
} // namespace na::zoned
