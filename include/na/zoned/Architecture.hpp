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
#include "na/zoned/NativeGates.hpp"

#include <array>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <functional>
#include <istream>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace na::zoned {
/// A 2D-Array of AOD traps
struct AOD {
  std::size_t id = 0;
  std::size_t siteSeparation = 0;
  std::size_t nRows = 0;
  std::size_t nCols = 0;

  /// Creates an AOD with default values.
  AOD() = default;
  /// Creates an AOD from a JSON specification.
  [[nodiscard]] static auto fromJSON(nlohmann::json aodSpec) -> AOD;
};

struct SLM;
/// An element of type Site identifies a concrete site in an SLM array.
using Site =
    std::tuple<std::reference_wrapper<const SLM>, std::size_t, std::size_t>;

/// A 2D-array of SLM traps.
struct SLM {
  std::size_t id = 0; ///< SLM identifier from the architecture specification.
  /// Separation of individual sites in x and y direction.
  std::pair<std::size_t, std::size_t> siteSeparation{0, 0};
  std::size_t nRows = 0; ///< number of rows
  std::size_t nCols = 0; ///< number of columns
  /// X,Y-coordinate of the left uppermost SLM.
  std::pair<std::size_t, std::size_t> location{0, 0};
  /**
   * If the SLM is used in entanglement zone, a pointer to all entanglement
   * SLMs in the same group.
   */
  const std::array<SLM, 2>* entanglementZone_ = nullptr;
  /// Identifier of the entanglement zone in the architecture specification.
  std::optional<std::size_t> entanglementId_ = std::nullopt;
  /// Creates an SLM with default values.
  SLM() = default;
  /// Creates an SLM array from a JSON specification.
  [[nodiscard]] static auto fromJSON(const nlohmann::json& slmSpec) -> SLM;
  /// Visit the traps on this array in row-major order.
  [[nodiscard]] auto sites() const {
    return std::views::iota(std::size_t{0}, nRows * nCols) |
           std::views::transform([this](std::size_t i) -> Site {
             return {*this, i / nCols, i % nCols};
           });
  }
  /// Return the site on this array closest to the physical coordinates.
  [[nodiscard]] auto nearestSite(size_t x, size_t y) const -> Site;
  /// @return true if the SLM is part of an entanglement zone.
  [[nodiscard]] auto isEntanglement() const -> bool {
    return entanglementZone_ != nullptr;
  }
  /// @return true, if the SLM is part of a storage zone.
  [[nodiscard]] auto isStorage() const -> bool { return !isEntanglement(); }
  /**
   * @return true, if both SLMs are equal, i.e., they have the same
   * location and dimensions.
   */
  [[nodiscard]] auto operator==(const SLM& other) const -> bool;
};
/// Address of a trap in the architecture specification.
struct SiteAddress {
  std::size_t slmId;
  std::size_t row;
  std::size_t column;
};
/// Storage or entanglement site for each qubit, indexed by qubit number.
using Placement = std::vector<Site>;
/**
 * An unordered map from an SLM to a value of type V.
 * @tparam V the type of the value
 */
template <class V>
using SLMMap = std::unordered_map<std::reference_wrapper<const SLM>, V>;
} // namespace na::zoned
/// Hash function for pairs where both unqualified types have a hash function.
template <class F, class S> struct std::hash<std::pair<F, S>> {
  size_t operator()(const std::pair<F, S>& p) const noexcept {
    const auto h1 =
        std::hash<std::remove_cv_t<std::remove_reference_t<F>>>{}(p.first);
    const auto h2 =
        std::hash<std::remove_cv_t<std::remove_reference_t<S>>>{}(p.second);
    return qc::combineHash(h1, h2);
  }
};
/// Hash function for 3-tuples where all unqualified types have a hash function.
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
/// Hash function for an SLM based on its location.
template <> struct std::hash<na::zoned::SLM> {
  size_t operator()(const na::zoned::SLM& slm) const noexcept {
    return std::hash<std::pair<size_t, size_t>>{}(slm.location);
  }
};
/// An array of length 2 where the unqualified type has a hash function.
template <class T> struct std::hash<std::array<T, 2>> {
  size_t operator()(const std::array<T, 2>& p) const noexcept {
    const auto h1 =
        std::hash<std::remove_cv_t<std::remove_reference_t<T>>>{}(p.front());
    const auto h2 =
        std::hash<std::remove_cv_t<std::remove_reference_t<T>>>{}(p.back());
    return qc::combineHash(h1, h2);
  }
};
/// Hash function for std::reference_wrapper
template <class T> struct std::hash<std::reference_wrapper<T>> {
  size_t operator()(const T& ref) const noexcept {
    return std::hash<std::remove_const_t<std::remove_reference_t<T>>>{}(ref);
  }
};
namespace std {
/// Equality operator for std::reference_wrapper
template <typename T>
bool operator==(const std::reference_wrapper<const T>& lhs,
                const std::reference_wrapper<const T>& rhs) {
  return lhs.get() == rhs.get();
}
} // namespace std
namespace na::zoned {
/// Class to define zone architecture.
struct Architecture {
  std::string name; ///< name of the architecture
  /**
   * All storage zones of the architecture. The objects are owned by the
   * Architecture class. Outside the class, the SLMs are only referenced.
   */
  std::vector<std::unique_ptr<SLM>> storageZones;
  /**
   * All entanglement zones of the architecture. Each entanglement zone
   * Outside the class, the SLMs are only referenced.
   */
  std::vector<std::unique_ptr<std::array<SLM, 2>>> entanglementZones;
  /**
   * All AODs of the architecture. The objects are owned by the Architecture
   * class. Outside the class, the AODs are only referenced.
   */
  std::vector<std::unique_ptr<AOD>> aods;
  /// MQT NAViz playback settings in micrometers and microseconds.
  struct Playback {
    double maxSpeed = 30;
    double load = 1;
    double store = 1;
    double ry = 1;
    double rz = 1;
    double cz = 1;
    double interaction = 10;
  };
  Playback playback;
  /// CZ target names in declaration order when imported from a machine file.
  std::vector<std::string> rydbergZoneNames;
  /// Allowed input gates, if the architecture declares them.
  std::optional<NativeGates> nativeGates;
  /// A struct to define the operation durations.
  struct OperationDurations {
    double timeAtomTransfer = 15;       ///< us
    double timeRydbergGate = 0.36;      ///< us
    double timeSingleQubitGate = 0.625; ///< us
  };
  /// Operation durations.
  std::optional<OperationDurations> operationDurations;
  /// A struct to define the operation fidelities.
  struct OperationFidelities {
    double fidelityRydbergGate = 0.995;
    double fidelitySingleQubitGate = 0.9997;
    double fidelityAtomTransfer = 0.999;
  };
  /// Operation fidelities.
  std::optional<OperationFidelities> operationFidelities;
  std::optional<double> qubitT1; ///< T1 time of the qubit in us
  /**
   * Minimum X coordinates of the different Rydberg zones, i.e., where the
   * Rydberg laser can affect the atoms.
   */
  std::vector<std::size_t> rydbergRangeMinX;
  /**
   * Maximum X coordinates of the different Rydberg zones, i.e., where the
   * Rydberg laser can affect the atoms.
   */
  std::vector<std::size_t> rydbergRangeMaxX;
  /**
   * Minimum Y coordinates of the different Rydberg zones, i.e., where the
   * Rydberg laser can affect the atoms.
   */
  std::vector<std::size_t> rydbergRangeMinY;
  /**
   * Maximum Y coordinates of the different Rydberg zones, i.e., where the
   * Rydberg laser can affect the atoms.
   */
  std::vector<std::size_t> rydbergRangeMaxY;

private:
  /// Nearest storage site for each entanglement trap.
  SLMMap<std::vector<std::vector<Site>>> entanglementToNearestStorageSite;

public:
  /**
   * Creates an Architecture from a JSON file.
   * @param filename the name of the file given as a string
   */
  [[nodiscard]] static auto fromJSONFile(const std::string& filename)
      -> Architecture {
    return fromJSON(std::ifstream(filename));
  }
  /**
   * Creates an Architecture from a JSON stream.
   * @param ifs the input stream containing the JSON specification
   */
  [[nodiscard]] static auto fromJSON(std::istream&& ifs) -> Architecture {
    return fromJSON(nlohmann::json::parse(std::move(ifs)));
  }
  /**
   * Creates an Architecture from a JSON string.
   * @param json the JSON string
   */
  [[nodiscard]] static auto fromJSONString(const std::string_view& json)
      -> Architecture {
    return fromJSON(nlohmann::json::parse(json));
  }
  /**
   * Creates an Architecture from a JSON object.
   * @param json the JSON specification
   */
  [[nodiscard]] static auto fromJSON(const nlohmann::json& json)
      -> Architecture;
  /**
   * @brief Load a zoned architecture from an MQT NAViz machine file.
   * @details Uses the same format and array order as fromNamachineString().
   * @throws std::invalid_argument If the file cannot be read or imported.
   */
  [[nodiscard]] static auto fromNamachineFile(const std::string& filename)
      -> Architecture;
  /**
   * @brief Load a zoned architecture from an MQT NAViz machine description.
   * @details Uses storage arrays in declaration order and pairs sites at
   * matching row and column indices. CZ instructions use the declared zone
   * names.
   * @throws std::invalid_argument If arrays are missing or the machine
   * cannot be represented by the zoned compiler.
   */
  [[nodiscard]] static auto fromNamachineString(std::string_view machine)
      -> Architecture;
  /// Creates an empty Architecture.
  Architecture() = default;
  // Explicitly delete copy constructor and copy assignment operator because the
  // SLMs and AODs owned by the Architecture cannot be copied.
  Architecture(const Architecture&) = delete;
  Architecture& operator=(const Architecture&) = delete;
  // Default move constructor and move assignment operator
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
   * @brief Return the bounds of all storage and entanglement arrays.
   * @details Each array extends one site spacing past its last column in x and
   * one site spacing past its last row in y.
   * @throws std::runtime_error If the architecture has no arrays.
   */
  [[nodiscard]] auto getGlobalZone() const -> GlobalZone;
  /**
   * @brief Return the CZ target name for a zero-based index in `rydberg_range`.
   */
  [[nodiscard]] static auto getRydbergZoneName(std::size_t index)
      -> std::string {
    return "zone_cz" + std::to_string(index);
  }
  /// Return the declared CZ target name or the default for a JSON architecture.
  [[nodiscard]] auto rydbergZoneName(std::size_t index) const -> std::string {
    return rydbergZoneNames.empty() ? getRydbergZoneName(index)
                                    : rydbergZoneNames.at(index);
  }
  /**
   * @brief Return the MQT NAViz `.namachine` description as a string.
   * @details Preserves array order, CZ zones, native gates, and declared
   * calibration.
   */
  [[nodiscard]] auto toNamachineString() const -> std::string;
  /// Return the MQT NAViz machine description.
  auto exportNAVizMachine() const -> std::string { return toNamachineString(); }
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
    const auto machine = exportNAVizMachine();
    std::ofstream(path) << machine;
  }
  /**
   * @brief Write the MQT NAViz machine description to a file.
   * @param filename Path to the output file.
   */
  auto exportNAVizMachine(const std::string& filename) const -> void {
    exportNAVizMachine(std::filesystem::path(filename));
  }
  /// Return the total number of traps in the storage arrays.
  [[nodiscard]] auto getStorageCapacity() const -> std::size_t;
  /**
   * @brief Fill storage arrays in architecture order, one row at a time.
   * @details If the first storage array starts at a smaller y-coordinate than
   * the first entanglement array, fill each array from its last row to its
   * first. Otherwise, start at row zero. Columns always start at zero.
   * @param nQubits Number of qubits to place.
   * @return Storage sites in qubit order.
   * @throws std::invalid_argument If the circuit exceeds storage capacity.
   */
  [[nodiscard]] auto makeInitialPlacement(std::size_t nQubits) const
      -> Placement;
  /**
   * @brief Resolve storage and entanglement trap addresses in qubit index
   * order.
   * @details Each address must identify one SLM and an in-bounds storage or
   * entanglement site. Two qubits cannot occupy the same position.
   * @param addresses The SLM ID, row, and column for each qubit.
   * @return The corresponding sites in this architecture.
   * @throws std::invalid_argument If an address is invalid or a site is
   * occupied twice.
   */
  [[nodiscard]] auto
  resolveInitialPlacement(std::span<const SiteAddress> addresses) const
      -> Placement;
  /// Resolve initial sites and reject any site outside storage.
  [[nodiscard]] auto
  resolveStoragePlacement(std::span<const SiteAddress> addresses) const
      -> Placement;
  /**
   * Check if the given position is a valid SLM position, i.e., whether the
   * given row and column are within the range of the SLM.
   */
  [[nodiscard]] auto isValidSLMPosition(const SLM& slm, std::size_t r,
                                        std::size_t c) const -> bool;
  /**
   * Compute the exact location of the SLM site given the row and column
   * indices expressed in coordinates in the global coordinate system.
   */
  [[nodiscard]] auto exactSLMLocation(const SLM& slm, std::size_t r,
                                      std::size_t c) const
      -> std::pair<std::size_t, std::size_t>;
  /// Compute the distance between two specific SLM sites
  auto distance(const SLM& idx1, std::size_t r1, std::size_t c1,
                const SLM& idx2, std::size_t r2, std::size_t c2) const
      -> double;
  /// Return the nearest storage site for an entanglement site.
  [[nodiscard]] auto nearestStorageSite(const SLM& slm, std::size_t r,
                                        std::size_t c) const -> const Site&;
  /// Choose an entanglement site for two sites in either order.
  [[nodiscard]] auto nearestEntanglementSite(const SLM& idx1, std::size_t r1,
                                             std::size_t c1, const SLM& idx2,
                                             std::size_t r2,
                                             std::size_t c2) const -> Site;
  /**
   * Return the maximum/sum of the distance to move two qubits to one rydberg
   * site. If the two qubits are in the same row, i.e., can be picked up
   * simultaneously, the maximum distance is returned. Otherwise, the
   * sum of the distances is returned.
   */
  auto nearestEntanglementSiteDistance(const SLM& slm1, std::size_t r1,
                                       std::size_t c1, const SLM& slm2,
                                       std::size_t r2, std::size_t c2) const
      -> double;
  /// Return the other site of a pair of entanglement sites.
  [[nodiscard]] auto otherEntanglementSite(const SLM& slm, std::size_t r,
                                           std::size_t c) const -> Site;

private:
  /// Initialize the logger if it is not already initialized.
  static auto initializeLog() -> void;
  /// Check trap coordinates, paired array dimensions, and CZ zone coverage.
  void validateGeometry() const;
  /// Compute the nearest storage site for each entanglement trap.
  auto preprocessing() -> void;
};
} // namespace na::zoned
