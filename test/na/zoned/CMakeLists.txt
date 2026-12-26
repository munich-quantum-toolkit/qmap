# Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
# Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
# All rights reserved.
#
# SPDX-License-Identifier: MIT
#
# Licensed under the MIT License

if(TARGET MQT::QMapNAZoned)
  file(GLOB SOURCES *.cpp)
  file(GLOB CIRCUITS circuits/*.qasm)
  # make list of files a comma separated list of strings
  string(REPLACE ";" "\",\"" CIRCUITS "\"${CIRCUITS}\"")
  package_add_test(mqt-qmap-na-zoned-test MQT::QMapNAZoned ${SOURCES})
  target_link_libraries(mqt-qmap-na-zoned-test PRIVATE MQT::CoreQASM)
  target_compile_definitions(
    mqt-qmap-na-zoned-test
    PRIVATE
      TEST_CIRCUITS=${CIRCUITS}
      TEST_GRID_ARCHITECTURE="${CMAKE_CURRENT_SOURCE_DIR}/architectures/grid.json"
      TEST_FOUR_ATOMS_ARCHITECTURE="${CMAKE_CURRENT_SOURCE_DIR}/architectures/four_atoms.json"
      TEST_TWO_STORAGE_ARRAYS_ARCHITECTURE="${CMAKE_CURRENT_SOURCE_DIR}/architectures/two_storage_arrays.json"
      TEST_NATIVE_GATES_ARCHITECTURE="${CMAKE_CURRENT_SOURCE_DIR}/architectures/native_gates.json")
endif()
