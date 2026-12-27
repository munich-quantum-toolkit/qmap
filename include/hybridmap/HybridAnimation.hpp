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

#include "HybridNeutralAtomArchitecture.hpp"
#include "NeutralAtomDefinitions.hpp"
#include "ir/Definitions.hpp"
#include "ir/operations/Operation.hpp"
#include "na/Playback.hpp"

#include <map>
#include <memory>
#include <string>
#include <utility>

namespace na {
/**
 * @brief Generate the MQT NAViz program and architecture for a schedule.
 * @details Track atom positions to include flying atoms in CZ gates.
 * @note The architecture reference passed to the constructor must remain valid
 * for the lifetime of this object.
 */
class AnimationAtoms {
protected:
  /** Map from discrete coordinate index to atom id. */
  std::map<CoordIndex, HwQubit> coordIdxToId;
  /** Map from atom id to continuous (x,y) coordinates. */
  std::map<HwQubit, std::pair<qc::fp, qc::fp>> idToCoord;
  const NeutralAtomArchitecture* arch;
  Playback playback;

public:
  /**
   * @brief Set the initial atom positions and playback settings.
   * @param initHwPos Initial grid position of each hardware qubit.
   * @param initFaPos Initial grid position of each flying ancilla.
   * @param architecture The hybrid mapper's architecture.
   * @param shuttlingSpeedFactor Factor applied to the shuttling speed.
   */
  AnimationAtoms(const std::map<HwQubit, CoordIndex>& initHwPos,
                 const std::map<HwQubit, CoordIndex>& initFaPos,
                 const NeutralAtomArchitecture& architecture,
                 qc::fp shuttlingSpeedFactor);

  /**
   * @brief Place the atoms at their initial positions in MQT NAViz.
   * @return One MQT NAViz instruction per atom with its position and label.
   */
  [[nodiscard]] std::string placeInitAtoms() const;
  /**
   * @brief Convert a quantum operation into MQT NAViz instructions.
   * @details Supports AOD load/store/move operations and standard gates.
   * - AodActivate: emits a load block with listed atoms.
   * - AodDeactivate: emits a store block with listed atoms.
   * - AodMove: updates internal coordinates by matching AOD start/end lists and
   *   emits move commands for affected atoms; also updates coordIdxToId for
   *   origin/target coordinate-index pairs.
   * - Multi-qubit gates: emits a grouped cz with all involved atoms.
   * - Single-qubit gates: emits a simple rz 1 for the target atom (independent
   * of the exact gate -> does not matter for visualization).
   * - Other operations are currently not supported for animation output.
   * @param op The operation to translate (uses coordinate indices as qubits).
   * @param startTime The animation timestamp to annotate the command with.
   * @return MQT NAViz instructions for the operation at the given time.
   */
  std::string opToNAViz(const std::unique_ptr<qc::Operation>& op,
                        qc::fp startTime);

  /// Return the architecture for the generated MQT NAViz program as JSON.
  [[nodiscard]] std::string getNAVizArchitectureString() const;
};

} // namespace na
