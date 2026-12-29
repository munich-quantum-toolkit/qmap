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

#include "Architecture.hpp"
#include "NativeGates.hpp"
#include "Types.hpp"
#include "code_generator/CodeGenerator.hpp"
#include "decomposer/NoOpDecomposer.hpp"
#include "ir/QuantumComputation.hpp"
#include "ir/operations/Operation.hpp"
#include "layout_synthesizer/PlaceAndRouteSynthesizer.hpp"
#include "layout_synthesizer/placer/HeuristicPlacer.hpp"
#include "layout_synthesizer/placer/VertexMatchingPlacer.hpp"
#include "layout_synthesizer/router/IndependentSetRouter.hpp"
#include "na/ir/NAComputation.hpp"
#include "reuse_analyzer/VertexMatchingReuseAnalyzer.hpp"
#include "scheduler/ASAPScheduler.hpp"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <functional>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <span>
#include <spdlog/spdlog.h>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace na::zoned {
#define SELF (*static_cast<ConcreteType*>(this))

/** @brief Compiler class that combines various components to compile quantum
 * circuits for neutral atom architectures.
 *
 * @details This class is a template that allows for different implementations
 * of the scheduler, reuse analyzer, placer, router, and code generator. It
 * provides a unified interface to compile quantum computations into
 * NAComputation objects. The components are linked together at compile time,
 * allowing for better performance than having the components as members of the
 * compiler and setting them at runtime.
 */
template <class ConcreteType, class Scheduler, class Decomposer,
          class ReuseAnalyzer, class LayoutSynthesizer, class CodeGenerator>
class Compiler : protected Scheduler,
                 protected Decomposer,
                 protected ReuseAnalyzer,
                 protected LayoutSynthesizer,
                 protected CodeGenerator {
  friend ConcreteType;

public:
  /**
   * Collection of the configuration parameters for the different components
   * of the compiler.
   */
  struct Config {
    /// Configuration for the scheduler
    typename Scheduler::Config schedulerConfig{};
    /// Configuration for the decomposer
    typename Decomposer::Config decomposerConfig{};
    /// Configuration for the reuse analyzer
    typename ReuseAnalyzer::Config reuseAnalyzerConfig{};
    /// Configuration for the layout synthesizer
    typename LayoutSynthesizer::Config layoutSynthesizerConfig{};
    /// Configuration for the code generator
    typename CodeGenerator::Config codeGeneratorConfig{};
    /// Log level for the compiler
    spdlog::level::level_enum logLevel = spdlog::level::info;
    NLOHMANN_DEFINE_TYPE_INTRUSIVE_WITH_DEFAULT(Config, schedulerConfig,
                                                decomposerConfig,
                                                reuseAnalyzerConfig,
                                                layoutSynthesizerConfig,
                                                codeGeneratorConfig, logLevel);
  };

  /**
   * Collection of statistics collected during the compilation process for the
   * different components.
   */
  struct Statistics {
    int64_t schedulingTime;    ///< Time taken for scheduling in us
    int64_t decomposingTime;   ///< Time taken for decomposing in us
    int64_t reuseAnalysisTime; ///< Time taken for reuse analysis in us
    /// Statistics collected during layout synthesis.
    typename LayoutSynthesizer::Statistics layoutSynthesizerStatistics;
    int64_t layoutSynthesisTime; ///< Time taken for layout synthesis in us
    int64_t codeGenerationTime;  ///< Time taken for code generation in us
    int64_t totalTime;           ///< Total time taken for the compilation in us
    NLOHMANN_DEFINE_TYPE_INTRUSIVE_ONLY_SERIALIZE(
        Statistics, schedulingTime, decomposingTime, reuseAnalysisTime,
        layoutSynthesizerStatistics, layoutSynthesisTime, codeGenerationTime,
        totalTime);
  };

private:
  std::reference_wrapper<const Architecture> architecture_;
  nlohmann::json config_;
  Statistics statistics_;

  /**
   * Construct a Compiler instance with the given architecture and
   * configuration.
   *
   * @param architecture The architecture to compile for.
   * @param config The configuration for the compiler.
   */
  Compiler(const Architecture& architecture, const Config& config)
      : Scheduler(architecture, config.schedulerConfig),
        Decomposer(architecture, config.decomposerConfig),
        ReuseAnalyzer(architecture, config.reuseAnalyzerConfig),
        LayoutSynthesizer(architecture, config.layoutSynthesizerConfig),
        CodeGenerator(architecture, config.codeGeneratorConfig),
        architecture_(architecture), config_(config) {
    spdlog::set_level(config.logLevel);
  }

  /**
   * Construct a Compiler instance with the given architecture and
   * default configuration.
   *
   * @param architecture The architecture to compile for.
   */
  explicit Compiler(const Architecture& architecture)
      : Compiler(architecture, {}) {}

  /// Check whether the current placement would couple an unintended pair.
  [[nodiscard]] auto hasCZConflict(const Placement& placement,
                                   const TwoQubitGateLayer& gates) const
      -> bool {
    const auto& architecture = architecture_.get();
    const auto radius = architecture.playback.interaction;
    // Only entanglement traps lie in CZ zones.
    struct Atom {
      std::size_t x;
      std::size_t y;
      std::size_t qubit;
    };
    std::vector<Atom> atoms;
    for (std::size_t q = 0; q < placement.size(); ++q) {
      const auto& [slm, row, col] = placement[q];
      if (slm.get().isEntanglement()) {
        const auto [x, y] = architecture.exactSLMLocation(slm, row, col);
        atoms.push_back({x, y, q});
      }
    }
    std::vector<std::size_t> partner(placement.size(), placement.size());
    for (const auto& [a, b] : gates) {
      partner.at(a) = b;
      partner.at(b) = a;
    }

    // Sort by x so the search can stop once the gap exceeds the radius.
    std::ranges::sort(atoms, {}, &Atom::x);
    std::size_t pairs = 0;
    for (std::size_t i = 0; i < atoms.size(); ++i) {
      const auto& a = atoms[i];
      for (std::size_t j = i + 1; j < atoms.size(); ++j) {
        const auto& b = atoms[j];
        const auto dx = static_cast<double>(b.x - a.x);
        if (dx > radius) {
          break;
        }
        const auto dy =
            static_cast<double>(std::max(a.y, b.y) - std::min(a.y, b.y));
        if (std::hypot(dx, dy) <= radius) {
          if (partner[a.qubit] != b.qubit) {
            if (gates.size() > 1) {
              return true;
            }
            throw std::invalid_argument("CZ pulse would also couple qubits " +
                                        std::to_string(a.qubit) + " and " +
                                        std::to_string(b.qubit) + ".");
          }
          ++pairs;
        }
      }
    }
    if (pairs != gates.size()) {
      throw std::invalid_argument(
          "CZ pulse does not reach every scheduled pair.");
    }
    return false;
  }

  /**
   * @brief Split CZ layers that still couple unintended pairs after placement.
   * @details Insert an empty single-qubit layer between the two halves to
   * preserve the order of the surrounding gates.
   * @param layers Decomposed gate layers to update in place.
   * @param placement The initial placement and the placements during and
   * after each CZ layer.
   * @return true if any layer was split. The compiler must then repeat reuse
   * analysis, placement, and routing.
   */
  [[nodiscard]] auto
  splitConflictingCZLayers(DecompositionResult& layers,
                           const std::vector<Placement>& placement) const
      -> bool {
    auto& [singleLayers, czLayers] = layers;
    bool split = false;
    // Work backwards so each layer still indexes its original placement.
    for (size_t i = czLayers.size(); i-- > 0;) {
      auto& gates = czLayers[i];
      if (!hasCZConflict(placement[2 * i + 1], gates)) {
        continue;
      }
      // Split evenly to minimize the number of idle atoms in either pulse.
      const auto half = gates.size() / 2;
      TwoQubitGateLayer rest(gates.begin() + static_cast<std::ptrdiff_t>(half),
                             gates.end());
      gates.resize(half);
      const auto after = static_cast<std::ptrdiff_t>(i + 1);
      czLayers.insert(czLayers.begin() + after, std::move(rest));
      // Keep single-qubit gates on either side of the original layer.
      singleLayers.emplace(singleLayers.begin() + after);
      split = true;
    }
    return split;
  }

public:
  /**
   * @brief Compile a circuit for a zoned neutral atom architecture.
   * @details If the architecture declares native gates, validate the circuit
   * before scheduling. To avoid unintended interactions, the compiler tries
   * other trap pairs before splitting a CZ layer into separate pulses.
   * @param qComp The quantum computation to compile.
   * @param initialSites Storage or entanglement trap addresses (SLM ID, row,
   * column) in qubit order. Omit to fill the storage arrays automatically.
   * @return The compiled neutral atom computation.
   * @throws std::invalid_argument If the circuit violates the native gate set,
   * a placement is invalid, a CZ pulse would couple unintended pairs, or
   * the compiler has too few vacant traps.
   */
  [[nodiscard]] auto compile(
      const qc::QuantumComputation& qComp,
      std::optional<std::span<const SiteAddress>> initialSites = std::nullopt)
      -> NAComputation {
    SPDLOG_INFO("*** MQT QMAP Zoned Neutral Atom Compiler ***");
#if SPDLOG_ACTIVE_LEVEL <= SPDLOG_LEVEL_DEBUG
    if (spdlog::should_log(spdlog::level::debug)) {
      SPDLOG_DEBUG("Used compiler settings:");
      std::string jsonStr =
          config_.dump(2); // Pretty-print with 2-space indentation
      std::istringstream iss(jsonStr);
      std::string line;
      while (std::getline(iss, line)) {
        SPDLOG_DEBUG(line);
      }
      SPDLOG_DEBUG("Number of qubits: {}", qComp.getNqubits());
      const auto nTwoQubitGates = static_cast<size_t>(
          std::count_if(qComp.cbegin(), qComp.cend(),
                        [](const std::unique_ptr<qc::Operation>& op) {
                          return op->getNqubits() == 2;
                        }));
      SPDLOG_DEBUG("Number of two-qubit gates: {}", nTwoQubitGates);
      const auto nSingleQubitGates = static_cast<size_t>(
          std::count_if(qComp.cbegin(), qComp.cend(),
                        [](const std::unique_ptr<qc::Operation>& op) {
                          return op->getNqubits() == 1;
                        }));
      SPDLOG_DEBUG("Number of single-qubit gates: {}", nSingleQubitGates);
    }
#endif // SPDLOG_ACTIVE_LEVEL <= SPDLOG_LEVEL_DEBUG

    const auto compilationStart = std::chrono::system_clock::now();
    if (initialSites && initialSites->size() != qComp.getNqubits()) {
      throw std::invalid_argument(
          "Initial placement requires " + std::to_string(qComp.getNqubits()) +
          " sites, got " + std::to_string(initialSites->size()) + ".");
    }
    const auto& architecture = architecture_.get();
    auto initialPlacement =
        initialSites ? architecture.resolveInitialPlacement(*initialSites)
                     : architecture.makeInitialPlacement(qComp.getNqubits());
    std::optional<qc::QuantumComputation> normalized;
    if (const auto& gates = architecture.nativeGates) {
      SPDLOG_DEBUG("Validating native gate set...");
      normalized = gates->validate(qComp);
    }

    SPDLOG_DEBUG("Scheduling...");
    const auto schedulingStart = std::chrono::system_clock::now();
    const auto& [singleQubitGateLayers, twoQubitGateLayers] =
        SELF.schedule(normalized ? *normalized : qComp);
    const auto schedulingEnd = std::chrono::system_clock::now();
    statistics_.schedulingTime =
        std::chrono::duration_cast<std::chrono::microseconds>(schedulingEnd -
                                                              schedulingStart)
            .count();
    SPDLOG_INFO("Time for scheduling: {}us", statistics_.schedulingTime);
#if SPDLOG_ACTIVE_LEVEL <= SPDLOG_LEVEL_DEBUG
    SPDLOG_DEBUG("Number of single-qubit gate layers: {}",
                 singleQubitGateLayers.size());
    SPDLOG_DEBUG("Number of two-qubit gate layers: {}",
                 twoQubitGateLayers.size());
    if (!twoQubitGateLayers.empty() &&
        spdlog::should_log(spdlog::level::debug)) {
      const auto& [min, sum, max] = std::accumulate(
          twoQubitGateLayers.cbegin(), twoQubitGateLayers.cend(),
          std::array<size_t, 3>{std::numeric_limits<size_t>::max(), 0UL, 0UL},
          [](const auto& acc, const auto& layer) -> std::array<size_t, 3> {
            const auto& [minAcc, sumAcc, maxAcc] = acc;
            const auto n = layer.size();
            return {std::min(minAcc, n), sumAcc + n, std::max(maxAcc, n)};
          });
      const auto avg = static_cast<double>(sum) /
                       static_cast<double>(twoQubitGateLayers.size());
      SPDLOG_DEBUG(
          "Number of two-qubit gates per layer: min: {}, avg: {}, max: {}", min,
          avg, max);
    }
#endif // SPDLOG_ACTIVE_LEVEL <= SPDLOG_LEVEL_DEBUG

    SPDLOG_DEBUG("Decomposing...");
    const auto decomposingStart = std::chrono::system_clock::now();
    auto layers = SELF.decompose(singleQubitGateLayers, twoQubitGateLayers);
    const auto decomposingEnd = std::chrono::system_clock::now();
    statistics_.decomposingTime =
        std::chrono::duration_cast<std::chrono::microseconds>(decomposingEnd -
                                                              decomposingStart)
            .count();
    SPDLOG_INFO("Time for decomposing: {}us", statistics_.decomposingTime);

    statistics_.reuseAnalysisTime = 0;
    statistics_.layoutSynthesisTime = 0;
    typename LayoutSynthesizer::Layout layout;
    while (true) {
      SPDLOG_DEBUG("Analyzing reuse...");
      const auto reuseStart = std::chrono::system_clock::now();
      const auto& reuseQubits = SELF.analyzeReuse(layers.twoQubitLayers);
      const auto layoutStart = std::chrono::system_clock::now();
      statistics_.reuseAnalysisTime +=
          std::chrono::duration_cast<std::chrono::microseconds>(layoutStart -
                                                                reuseStart)
              .count();

      SPDLOG_DEBUG("Synthesizing layout...");
      layout = LayoutSynthesizer::synthesize(
          std::move(initialPlacement), layers.twoQubitLayers, reuseQubits);
      const auto layoutEnd = std::chrono::system_clock::now();
      statistics_.layoutSynthesisTime +=
          std::chrono::duration_cast<std::chrono::microseconds>(layoutEnd -
                                                                layoutStart)
              .count();
      if (!splitConflictingCZLayers(layers, layout.placement)) {
        break;
      }
      // A split changes which atoms can stay in the zone between pulses.
      initialPlacement = std::move(layout.placement.front());
    }
    statistics_.layoutSynthesizerStatistics =
        SELF.getLayoutSynthesisStatistics();
    SPDLOG_INFO("Time for reuse analysis: {}us", statistics_.reuseAnalysisTime);
    SPDLOG_INFO("Time for layout synthesis: {}us",
                statistics_.layoutSynthesisTime);

    SPDLOG_DEBUG("Generating code...");
    const auto codeGenerationStart = std::chrono::system_clock::now();
    NAComputation code = SELF.generate(layers.singleQubitLayers,
                                       layout.placement, layout.routing);
    const auto codeGenerationEnd = std::chrono::system_clock::now();
    assert(code.validate().first);
    statistics_.codeGenerationTime =
        std::chrono::duration_cast<std::chrono::microseconds>(
            codeGenerationEnd - codeGenerationStart)
            .count();
    SPDLOG_INFO("Time for code generation: {}us",
                statistics_.codeGenerationTime);

    statistics_.totalTime =
        std::chrono::duration_cast<std::chrono::microseconds>(
            codeGenerationEnd - compilationStart)
            .count();
    SPDLOG_INFO("Total time: {}us", statistics_.totalTime);
    return code;
  }

  /// @return the statistics collected during the compilation process.
  [[nodiscard]] auto getStatistics() const -> const Statistics& {
    return statistics_;
  }
};

class RoutingAgnosticSynthesizer
    : public PlaceAndRouteSynthesizer<RoutingAgnosticSynthesizer,
                                      VertexMatchingPlacer,
                                      IndependentSetRouter> {
public:
  RoutingAgnosticSynthesizer(const Architecture& architecture,
                             const Config& config)
      : PlaceAndRouteSynthesizer(architecture, config) {}

  explicit RoutingAgnosticSynthesizer(const Architecture& architecture)
      : PlaceAndRouteSynthesizer(architecture) {}
};

class RoutingAgnosticCompiler final
    : public Compiler<RoutingAgnosticCompiler, ASAPScheduler, NoOpDecomposer,
                      VertexMatchingReuseAnalyzer, RoutingAgnosticSynthesizer,
                      CodeGenerator> {
public:
  RoutingAgnosticCompiler(const Architecture& architecture,
                          const Config& config)
      : Compiler(architecture, config) {}

  explicit RoutingAgnosticCompiler(const Architecture& architecture)
      : Compiler(architecture) {}
};

class RoutingAwareSynthesizer
    : public PlaceAndRouteSynthesizer<RoutingAwareSynthesizer, HeuristicPlacer,
                                      IndependentSetRouter> {
public:
  RoutingAwareSynthesizer(const Architecture& architecture,
                          const Config& config)
      : PlaceAndRouteSynthesizer(architecture, config) {}

  explicit RoutingAwareSynthesizer(const Architecture& architecture)
      : PlaceAndRouteSynthesizer(architecture) {}
};

class RoutingAwareCompiler final
    : public Compiler<RoutingAwareCompiler, ASAPScheduler, NoOpDecomposer,
                      VertexMatchingReuseAnalyzer, RoutingAwareSynthesizer,
                      CodeGenerator> {
public:
  RoutingAwareCompiler(const Architecture& architecture, const Config& config)
      : Compiler(architecture, config) {}

  explicit RoutingAwareCompiler(const Architecture& architecture)
      : Compiler(architecture) {}
};
} // namespace na::zoned
