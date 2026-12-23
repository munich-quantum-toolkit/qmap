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

#include "hybridmap/NeutralAtomArchitecture.hpp"
#include "hybridmap/NeutralAtomDefinitions.hpp"
#include "ir/Definitions.hpp"
#include "ir/QuantumComputation.hpp"

#include <cstdint>
#include <deque>
#include <filesystem>
#include <map>
#include <spdlog/spdlog.h>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace na {
/**
 * @brief Aggregated metrics produced by the neutral atom scheduler.
 * @details Captures timing and fidelity information over the entire scheduled
 * circuit: total execution (makespan), accumulated idle time, raw gate fidelity
 * product (excluding decoherence), overall fidelity (including idle
 * decoherence), and counts of selected operation types.
 */
struct SchedulerResults {
  qc::fp totalExecutionTime;
  qc::fp totalIdleTime;
  qc::fp totalGateFidelities;
  qc::fp totalFidelities;
  uint32_t nCZs = 0;
  uint32_t nAodActivate = 0;
  uint32_t nAodMove = 0;

  /**
   * @brief Construct and initialize scheduler result metrics.
   * @param executionTime Overall makespan (end time of last operation).
   * @param idleTime Sum of idle time across qubits: end_time * n_qubits -
   * total_gate_time.
   * @param gateFidelities Product of native gate fidelities (excluding
   * decoherence).
   * @param fidelities Overall fidelity including idle-time decoherence.
   * @param cZs Number of CZ operations.
   * @param aodActivate Number of AOD activation operations.
   * @param aodMove Number of AOD shuttling/move operations.
   */
  SchedulerResults(const qc::fp executionTime, const qc::fp idleTime,
                   const qc::fp gateFidelities, const qc::fp fidelities,
                   const uint32_t cZs, const uint32_t aodActivate,
                   const uint32_t aodMove)
      : totalExecutionTime(executionTime), totalIdleTime(idleTime),
        totalGateFidelities(gateFidelities), totalFidelities(fidelities),
        nCZs(cZs), nAodActivate(aodActivate), nAodMove(aodMove) {}

  /**
   * @brief Export a compact CSV line with execution time, idle time, fidelity.
   * @return String formatted as: totalExecutionTime, totalIdleTime,
   * totalFidelities
   */
  [[nodiscard]] std::string toCsv() const {
    std::stringstream ss;
    ss << totalExecutionTime << ", " << totalIdleTime << "," << totalFidelities;
    return ss.str();
  }

  /**
   * @brief Export selected metrics to a key-value map.
   * @details Includes totalExecutionTime, totalIdleTime, totalGateFidelities,
   * totalFidelities, nCZs, nAodActivate, nAodMove.
   * @return Unordered map from metric names to numeric values.
   */
  [[maybe_unused]] [[nodiscard]] std::unordered_map<std::string, qc::fp>
  toMap() const {
    std::unordered_map<std::string, qc::fp> result;
    result["totalExecutionTime"] = totalExecutionTime;
    result["totalIdleTime"] = totalIdleTime;
    result["totalGateFidelities"] = totalGateFidelities;
    result["totalFidelities"] = totalFidelities;
    result["nCZs"] = nCZs;
    result["nAodActivate"] = static_cast<qc::fp>(nAodActivate);
    result["nAodMove"] = static_cast<qc::fp>(nAodMove);
    return result;
  }
};

/**
 * @brief Schedules quantum circuits on a neutral atom architecture.
 * @details Iterates operations chronologically assigning earliest feasible
 * start times respecting per-gate durations, multi-qubit blocking windows (e.g.
 * Rydberg interaction zones), and AOD move/activation timing. Optionally
 * records visualization artifacts for animation.
 */
class NeutralAtomScheduler {
protected:
  const NeutralAtomArchitecture* arch;
  std::string animation;
  std::string animationArchitecture;

public:
  NeutralAtomScheduler() = delete;
  /**
   * @brief Construct with a given neutral atom architecture.
   * @param architecture Architecture reference whose timing data is used.
   */
  explicit NeutralAtomScheduler(const NeutralAtomArchitecture& architecture)
      : arch(&architecture) {}

  /**
   * @brief Schedule a quantum circuit on the architecture.
   * @details Greedily assigns earliest feasible start times to each operation
   * while tracking per-qubit availability and multi-qubit blocking intervals.
   * Generates optional animation traces.
   * @param qc Quantum circuit to schedule.
   * @param initHwPos Initial atom positions indexed by hardware qubit.
   * @param initFaPos Initial AOD focus array positions indexed by hardware
   * qubit.
   * @param verbose If true, prints progress and summary to stdout.
   * @param createAnimationCsv If true, generate the program and architecture
   * for MQT NAViz.
   * @param shuttlingSpeedFactor Factor applied to the shuttling speed
   * (1.0 = unchanged).
   * @return SchedulerResults containing makespan, idle time, fidelity metrics,
   * and operation counts.
   */
  SchedulerResults schedule(const qc::QuantumComputation& qc,
                            const std::map<HwQubit, CoordIndex>& initHwPos,
                            const std::map<HwQubit, CoordIndex>& initFaPos,
                            bool verbose, bool createAnimationCsv = false,
                            qc::fp shuttlingSpeedFactor = 1.0);

  /**
   * @brief Return the architecture as JSON for MQT NAViz playback.
   * @note Populated only if schedule() ran with createAnimationCsv=true.
   */
  [[nodiscard]] std::string getAnimationArchitecture() const {
    return animationArchitecture;
  }
  /**
   * @brief Return the program for MQT NAViz.
   * @note Populated only if schedule() ran with createAnimationCsv=true.
   */
  [[nodiscard]] std::string getAnimationViz() const { return animation; }

  /**
   * @brief Save the scheduled program and architecture for MQT NAViz.
   * @param programPath Path to the program file.
   * @param architecturePath Path to the architecture file.
   * @throws std::runtime_error If an output file cannot be written.
   */
  void saveAnimationFiles(const std::filesystem::path& programPath,
                          const std::filesystem::path& architecturePath) const;

  // Helper Print functions
  /**
   * @brief Print a human-readable summary of scheduling results.
   * @param totalExecutionTimes Per-qubit cumulative execution times.
   * @param totalIdleTime Sum of idle time across all qubits.
   * @param totalGateFidelities Product of native gate fidelities.
   * @param totalFidelities Overall fidelity including idle-time decoherence.
   * @param nCZs Count of CZ gates.
   * @param nAodActivate Count of AOD activation operations.
   * @param nAodMove Count of AOD move operations.
   */
  static void printSchedulerResults(std::vector<qc::fp>& totalExecutionTimes,
                                    qc::fp totalIdleTime,
                                    qc::fp totalGateFidelities,
                                    qc::fp totalFidelities, uint32_t nCZs,
                                    uint32_t nAodActivate, uint32_t nAodMove);
};

} // namespace na
