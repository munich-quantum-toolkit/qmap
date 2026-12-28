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

#include <cmath>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace na {
/// MQT NAViz playback settings in micrometers and microseconds.
struct Playback {
  double maxSpeed = 30;
  double load = 1;
  double store = 1;
  double ry = 1;
  double rz = 1;
  double cz = 1;
  double interaction = 10;

  /**
   * @brief Check that a positive value is in the MQT NAViz playback range.
   * @details Both readers use the powers of ten that fit in a ratio of two
   * unsigned 64-bit integers after conversion to double.
   * @throws std::invalid_argument If the value is outside the playback range.
   */
  static void validateMagnitude(const double value) {
    if (!std::isfinite(value) || value < 1e-19 || value >= 0x1p64) {
      throw std::invalid_argument(
          "Number exceeds the MQT NAViz playback range.");
    }
  }

  /// Check the speed, durations, and interaction radius for MQT NAViz.
  void validate() const {
    for (const auto value : {maxSpeed, load, store, ry, rz, cz, interaction}) {
      validateMagnitude(value);
    }
  }

  /// Write the playback settings to the architecture.
  void writeTo(nlohmann::json& json) const {
    validate();
    json["movement"] = {{"max_speed", maxSpeed}};
    json["time"] = {
        {"load", load}, {"store", store}, {"ry", ry},
        {"rz", rz},     {"cz", cz},       {"unit", "us"},
    };
    json["distance"] = {{"interaction", interaction}, {"unit", "um"}};
  }
};
} // namespace na
