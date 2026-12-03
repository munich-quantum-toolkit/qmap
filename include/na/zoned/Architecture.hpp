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

#include <array>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <functional>
#include <istream>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace na::zoned {
/**
 * @brief An acousto-optic deflector (AOD) provides a rectangular array of
 * movable traps.
 */
struct AOD {
  std::size_t id = 0;
  std::size_t siteSeparation = 0;
  std::size_t nRows = 0;
  std::size_t nCols = 0;

  /**
   * @brief Construct an empty AOD array.
   */
  AOD() = default;
  /**
   * @brief Read an AOD array from its JSON specification.
   */
  [[nodiscard]] static auto fromJSON(nlohmann::json aodSpec) -> AOD;
};

/**
 * @brief A spatial light modulator (SLM) provides a rectangular array of fixed
 * traps.
 */
struct SLM {
  /**
   * @brief This identifier appears in the trap names exported to MQT NAViz.
   */
  std::size_t id = 0;
  /**
   * @brief The first value gives the column spacing and the second gives the
   * row spacing.
   */
  std::pair<std::size_t, std::size_t> siteSeparation{0, 0};
  /**
   * @brief Each column contains this many trap sites.
   */
  std::size_t nRows = 0;
  /**
   * @brief Each row contains this many trap sites.
   */
  std::size_t nCols = 0;
  /**
   * @brief This (x, y) position locates the site at row 0, column 0.
   */
  std::pair<std::size_t, std::size_t> location{0, 0};
  /**
   * @brief This pointer identifies the SLM pair in an entanglement zone.
   * @details Storage SLMs have a null pointer.
   */
  const std::array<SLM, 2>* entanglementZone_ = nullptr;
  /**
   * @brief This identifier appears in the CZ zone name exported to MQT NAViz.
   */
  std::optional<std::size_t> entanglementId_ = std::nullopt;
  /**
   * @brief Construct an empty SLM array.
   */
  SLM() = default;
  /**
   * @brief Read an SLM array from its JSON specification.
   */
  [[nodiscard]] static auto fromJSON(nlohmann::json slmSpec) -> SLM;
  /**
   * @brief Check whether this SLM belongs to an entanglement zone.
   */
  [[nodiscard]] auto isEntanglement() const -> bool {
    return entanglementZone_ != nullptr;
  }
  /**
   * @brief Check whether this SLM belongs to a storage zone.
   */
  [[nodiscard]] auto isStorage() const -> bool { return !isEntanglement(); }
  /**
   * @brief Compare the geometry and entanglement zone of two SLMs.
   * @details Equality requires the same location, row and column counts, site
   * spacing, and entanglement zone pointer.
   */
  [[nodiscard]] auto operator==(const SLM& other) const -> bool;
};
/**
 * @brief Identify a site by its SLM, row, and column.
 */
using Site =
    std::tuple<std::reference_wrapper<const SLM>, std::size_t, std::size_t>;
/**
 * @brief Map each SLM to a value.
 * @tparam V Type of the mapped value.
 */
template <class V>
using SLMMap = std::unordered_map<std::reference_wrapper<const SLM>, V>;
} // namespace na::zoned
/**
 * @brief Combine the hashes of both elements of a pair.
 */
template <class F, class S> struct std::hash<std::pair<F, S>> {
  size_t operator()(const std::pair<F, S>& p) const noexcept {
    const auto h1 =
        std::hash<std::remove_cv_t<std::remove_reference_t<F>>>{}(p.first);
    const auto h2 =
        std::hash<std::remove_cv_t<std::remove_reference_t<S>>>{}(p.second);
    return qc::combineHash(h1, h2);
  }
};
/**
 * @brief Combine the hashes of all three tuple elements.
 */
template <class S, class T, class U> struct std::hash<std::tuple<S, T, U>> {
  size_t operator()(const std::tuple<S, T, U>& t) const noexcept {
    const auto h1 = std::hash<std::remove_cv_t<std::remove_reference_t<S>>>{}(
        std::get<0>(t));
    const auto h2 = std::hash<std::remove_cv_t<std::remove_reference_t<T>>>{}(
        std::get<1>(t));
    const auto h3 = std::hash<std::remove_cv_t<std::remove_reference_t<U>>>{}(
        std::get<2>(t));
    return qc::combineHash(qc::combineHash(h1, h2), h3);
  }
};
/**
 * @brief Hash an SLM by its location.
 */
template <> struct std::hash<na::zoned::SLM> {
  size_t operator()(const na::zoned::SLM& slm) const noexcept {
    return std::hash<std::pair<size_t, size_t>>{}(slm.location);
  }
};
/**
 * @brief Combine the hashes of both array elements.
 */
template <class T> struct std::hash<std::array<T, 2>> {
  size_t operator()(const std::array<T, 2>& p) const noexcept {
    const auto h1 =
        std::hash<std::remove_cv_t<std::remove_reference_t<T>>>{}(p.front());
    const auto h2 =
        std::hash<std::remove_cv_t<std::remove_reference_t<T>>>{}(p.back());
    return qc::combineHash(h1, h2);
  }
};
/**
 * @brief Hash the value held by a reference wrapper.
 */
template <class T> struct std::hash<std::reference_wrapper<T>> {
  size_t operator()(const T& ref) const noexcept {
    return std::hash<std::remove_const_t<std::remove_reference_t<T>>>{}(ref);
  }
};
namespace std {
/**
 * @brief Compare the values held by two reference wrappers.
 */
template <typename T>
bool operator==(const std::reference_wrapper<const T>& lhs,
                const std::reference_wrapper<const T>& rhs) {
  return lhs.get() == rhs.get();
}
} // namespace std
namespace na::zoned {
/**
 * @brief A zoned neutral-atom architecture defines storage and entanglement
 * zones.
 * @details The architecture owns the storage SLMs, the pair of SLMs in each
 * entanglement zone, and the AODs. Sites refer to these SLMs.
 */
struct Architecture {
  /**
   * @brief The exporter writes this name to the MQT NAViz machine file.
   */
  std::string name;
  /**
   * @brief Each entry owns one storage SLM.
   */
  std::vector<std::unique_ptr<SLM>> storageZones;
  /**
   * @brief Each entry owns the pair of SLMs in one entanglement zone.
   */
  std::vector<std::unique_ptr<std::array<SLM, 2>>> entanglementZones;
  /**
   * @brief Each entry owns one AOD array.
   */
  std::vector<std::unique_ptr<AOD>> aods;
  /**
   * @brief Specify durations for gates and atom transfers.
   */
  struct OperationDurations {
    /**
     * @brief An atom transfer takes this many microseconds.
     */
    double timeAtomTransfer = 15;
    /**
     * @brief A Rydberg gate takes this many microseconds.
     */
    double timeRydbergGate = 0.36;
    /**
     * @brief A single-qubit gate takes this many microseconds.
     */
    double timeSingleQubitGate = 0.625;
  };
  /**
   * @brief This field holds the operation durations supplied in the JSON input.
   */
  std::optional<OperationDurations> operationDurations;
  /**
   * @brief Specify fidelities for gates and atom transfers.
   */
  struct OperationFidelities {
    double fidelityRydbergGate = 0.995;
    double fidelitySingleQubitGate = 0.9997;
    double fidelityAtomTransfer = 0.999;
  };
  /**
   * @brief This field holds the operation fidelities supplied in the JSON
   * input.
   */
  std::optional<OperationFidelities> operationFidelities;
  /**
   * @brief Record the qubit relaxation time (T1) in microseconds.
   */
  std::optional<double> qubitT1;
  /**
   * @brief Give the minimum x coordinate of each Rydberg zone.
   */
  std::vector<std::size_t> rydbergRangeMinX;
  /**
   * @brief Give the maximum x coordinate of each Rydberg zone.
   */
  std::vector<std::size_t> rydbergRangeMaxX;
  /**
   * @brief Give the minimum y coordinate of each Rydberg zone.
   */
  std::vector<std::size_t> rydbergRangeMinY;
  /**
   * @brief Give the maximum y coordinate of each Rydberg zone.
   */
  std::vector<std::size_t> rydbergRangeMaxY;

private:
  /**
   * @brief Map each entanglement site to its nearest storage site.
   */
  SLMMap<std::vector<std::vector<Site>>> entanglementToNearestStorageSite;
  /**
   * @brief Map each pair of storage sites to a common entanglement site.
   */
  SLMMap<std::vector<std::vector<SLMMap<std::vector<std::vector<Site>>>>>>
      storageToNearestEntanglementSite;

public:
  /**
   * @brief Read a zoned architecture from a JSON file.
   * @param filename Path to the architecture file.
   */
  [[nodiscard]] static auto fromJSONFile(const std::string& filename)
      -> Architecture {
    return fromJSON(std::ifstream(filename));
  }
  /**
   * @brief Read a zoned architecture from a JSON stream.
   * @param ifs Input stream containing the architecture specification.
   */
  [[nodiscard]] static auto fromJSON(std::istream&& ifs) -> Architecture {
    return fromJSON(nlohmann::json::parse(std::move(ifs)));
  }
  /**
   * @brief Parse a zoned architecture from a JSON string.
   * @param json Text of the architecture specification.
   */
  [[nodiscard]] static auto fromJSONString(const std::string_view& json)
      -> Architecture {
    return fromJSON(nlohmann::json::parse(json));
  }
  /**
   * @brief Build a zoned architecture from a JSON object.
   * @param json Parsed architecture specification.
   */
  [[nodiscard]] static auto fromJSON(const nlohmann::json& json)
      -> Architecture;
  /**
   * @brief Construct an empty architecture.
   */
  Architecture() = default;
  Architecture(const Architecture&) = delete;
  Architecture& operator=(const Architecture&) = delete;
  Architecture(Architecture&&) noexcept = default;
  Architecture& operator=(Architecture&&) noexcept = default;
  /**
   * @brief Global rotations target this rectangle in architecture coordinates.
   */
  struct GlobalZone {
    static constexpr auto name = "global";
    std::size_t minX;
    std::size_t minY;
    std::size_t maxX;
    std::size_t maxY;
  };
  /**
   * @brief Return the bounding rectangle of all storage arrays.
   * @details Each array extends one site spacing past its last column in x and
   * one site spacing past its last row in y.
   */
  [[nodiscard]] auto getGlobalZone() const -> GlobalZone;
  /**
   * @brief Return the MQT NAViz `.namachine` description as a string.
   * @details The description lists trap positions, the `global` zone for Y
   * rotations, and the Rydberg zones for CZ gates.
   */
  auto exportNAVizMachine() const -> std::string;
  /**
   * @brief Write the MQT NAViz machine description to a stream.
   * @param os Output stream for the machine description.
   */
  auto exportNAVizMachine(std::ostream&& os) const -> void {
    os << exportNAVizMachine();
  }
  /**
   * @brief Write the MQT NAViz machine description to a stream.
   * @param os Output stream for the machine description.
   */
  auto exportNAVizMachine(std::ostream& os) const -> void {
    exportNAVizMachine(std::move(os));
  }
  /**
   * @brief Write the MQT NAViz machine description to a file.
   * @param path Path to the output file.
   */
  auto exportNAVizMachine(const std::filesystem::path& path) const -> void {
    exportNAVizMachine(std::ofstream(path));
  }
  /**
   * @brief Write the MQT NAViz machine description to a file.
   * @param filename Path to the output file.
   */
  auto exportNAVizMachine(const std::string& filename) const -> void {
    exportNAVizMachine(std::filesystem::path(filename));
  }
  /**
   * @brief Check whether the row and column lie within the SLM array.
   */
  [[nodiscard]] auto isValidSLMPosition(const SLM& slm, std::size_t r,
                                        std::size_t c) const -> bool;
  /**
   * @brief Return the (x, y) coordinates of an SLM site in the architecture.
   */
  [[nodiscard]] auto exactSLMLocation(const SLM& slm, std::size_t r,
                                      std::size_t c) const
      -> std::pair<std::size_t, std::size_t>;
  /**
   * @brief Compute the Euclidean distance between two SLM sites.
   */
  auto distance(const SLM& idx1, std::size_t r1, std::size_t c1,
                const SLM& idx2, std::size_t r2, std::size_t c2) const
      -> double;
  /**
   * @brief Look up the nearest storage site for an entanglement site.
   */
  auto nearestStorageSite(const SLM& slm, std::size_t r, std::size_t c) const
      -> const
      std::tuple<std::reference_wrapper<const SLM>, std::size_t, std::size_t>&;
  /**
   * @brief Look up the entanglement site chosen for a pair of storage sites.
   */
  auto nearestEntanglementSite(const SLM& idx1, std::size_t r1, std::size_t c1,
                               const SLM& idx2, std::size_t r2,
                               std::size_t c2) const -> const
      std::tuple<std::reference_wrapper<const SLM>, std::size_t, std::size_t>&;
  /**
   * @brief Compute the travel distance from two storage sites to their common
   * entanglement site.
   * @details For sites in the same row of the same SLM, return the longer of
   * the two distances because the atoms can move together. For all other pairs,
   * return the sum.
   */
  auto nearestEntanglementSiteDistance(const SLM& slm1, std::size_t r1,
                                       std::size_t c1, const SLM& slm2,
                                       std::size_t r2, std::size_t c2) const
      -> double;
  /**
   * @brief Return the site at the same row and column on the paired
   * entanglement SLM.
   */
  auto otherEntanglementSite(const SLM& slm, std::size_t r, std::size_t c) const
      -> std::tuple<std::reference_wrapper<const SLM>, std::size_t,
                    std::size_t>;

private:
  /**
   * @brief Initialize the logger if needed.
   */
  static auto initializeLog() -> void;
  /**
   * @brief Build the lookup tables for transfers between storage and
   * entanglement sites.
   */
  auto preprocessing() -> void;
  /**
   * @brief Find the storage SLM whose bounding rectangle is closest to (x, y).
   */
  [[nodiscard]] auto findNearestStorageSLM(size_t x, size_t y) const
      -> const SLM&;
  /**
   * @brief Select an entanglement SLM for two storage positions.
   * @details Choose the SLM with the smallest lower bound on the total distance
   * from both positions to a common site.
   */
  [[nodiscard]] auto findNearestEntanglementSLM(size_t x, size_t y,
                                                size_t otherX,
                                                size_t otherY) const
      -> const SLM&;
};
} // namespace na::zoned
