/*
 * Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
 * Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
 * All rights reserved.
 *
 * SPDX-License-Identifier: MIT
 *
 * Licensed under the MIT License
 */

#include "ir/Definitions.hpp"
#include "ir/QuantumComputation.hpp"
#include "ir/operations/CompoundOperation.hpp"
#include "ir/operations/Control.hpp"
#include "ir/operations/OpType.hpp"
#include "ir/operations/StandardOperation.hpp"
#include "na/ir/NAComputation.hpp"
#include "na/ir/entities/Location.hpp"
#include "na/ir/entities/Zone.hpp"
#include "na/ir/operations/NAComputationGlobalCZOperation.hpp"
#include "na/ir/operations/NAComputationGlobalOperation.hpp"
#include "na/zoned/Architecture.hpp"
#include "na/zoned/Compiler.hpp"
#include "qasm3/Importer.hpp"

#include <cstddef>
#include <fstream>
#include <gmock/gmock-matchers.h>
#include <gtest/gtest.h>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace na::zoned {

TEST(ZonedCompilerTest, CompileImportedArchitecture) {
  qc::QuantumComputation circuit(4);
  circuit.cz(0, 1);
  circuit.cz(0, 2);
  circuit.cz(0, 3);
  const auto check = [&](const Architecture& arch, double shift,
                         const char* zoneName) {
    SCOPED_TRACE(shift);
    const auto program = RoutingAgnosticCompiler(arch).compile(circuit);
    const auto& atoms = program.getAtoms();
    ASSERT_EQ(atoms.size(), 4);
    for (size_t q = 0; q < atoms.size(); ++q) {
      EXPECT_EQ(program.getInitialLocations().at(atoms[q].get()),
                (Location{16 + 8 * static_cast<double>(q) + shift, 8}));
    }
    size_t partner = 0;
    for (const auto& op : program) {
      if (!op->is<NAComputationGlobalCZOperation>()) {
        continue;
      }
      ++partner;
      const auto& zones = op->as<NAComputationGlobalCZOperation>().getZones();
      ASSERT_EQ(zones.size(), 1);
      EXPECT_EQ(zones.front()->getName(), zoneName);
      std::vector<Location> occupied;
      for (size_t q = 0; q < atoms.size(); ++q) {
        const auto site =
            program.getLocationOfAtomAfterOperation(*atoms[q], *op);
        if (zones.front()->contains(site)) {
          EXPECT_TRUE(q == 0 || q == partner) << q;
          occupied.push_back(site);
        }
      }
      EXPECT_THAT(occupied, ::testing::UnorderedElementsAre(Location{8, 40},
                                                            Location{14, 40}));
    }
    EXPECT_EQ(partner, 3);
  };
  const auto architecture =
      Architecture::fromFile(TEST_FOUR_ATOMS_ARCHITECTURE);
  EXPECT_FALSE(architecture.entanglementZones.at(0)->front().entanglementId_);
  check(architecture, 0, "interaction_area");
  auto shifted = architecture.toJSON();
  shifted["storage"][0]["origin"][0] = 20;
  check(Architecture::fromJSON(shifted), 4, "interaction_area");
}

class NativeGateTest : public ::testing::Test {
protected:
  Architecture arch = Architecture::fromFile(TEST_NATIVE_GATES_ARCHITECTURE);
  RoutingAgnosticCompiler compiler{arch};
};

TEST_F(NativeGateTest, ExplicitGlobalTargets) {
  qc::QuantumComputation circuit(3);
  circuit.emplace_back<qc::StandardOperation>(qc::Targets{2, 0, 1}, qc::H);
  EXPECT_TRUE(compiler.compile(circuit).validate().first);

  circuit.emplace_back<qc::StandardOperation>(qc::Targets{0, 1, 1}, qc::H);
  EXPECT_THROW(std::ignore = compiler.compile(circuit), std::invalid_argument);

  qc::QuantumComputation barrier(3);
  barrier.emplace_back<qc::StandardOperation>(qc::Targets{0, 1, 3},
                                              qc::Barrier);
  EXPECT_THROW(std::ignore = compiler.compile(barrier), std::invalid_argument);
}

class CustomScheduler : public ASAPScheduler {
public:
  using ASAPScheduler::ASAPScheduler;
  auto schedule(const qc::QuantumComputation& circuit) const
      -> SchedulerResult override {
    EXPECT_EQ(circuit.getName(), "broadcast");
    EXPECT_EQ(circuit.getNancillae(), 1U);
    EXPECT_TRUE(circuit.getQuantumRegisters().contains("data"));
    EXPECT_DOUBLE_EQ(circuit.getGlobalPhase(), 0.125);
    return ASAPScheduler::schedule(circuit);
  }
};

class CustomCompiler final
    : public Compiler<CustomCompiler, CustomScheduler, NoOpDecomposer,
                      VertexMatchingReuseAnalyzer, RoutingAgnosticSynthesizer,
                      CodeGenerator> {
public:
  explicit CustomCompiler(const Architecture& arch) : Compiler(arch) {}
};

TEST_F(NativeGateTest, ConsecutiveGlobalLayers) {
  const std::string start =
      R"(OPENQASM 2.0; include "qelib1.inc"; qreg q[2]; ry(0.25) q[0];)";
  for (const auto* tail :
       {"", "ry(0.25) q[0];", "ry(0.5) q[1];", "rz(0.5) q[0]; ry(0.25) q[1];",
        "barrier q; ry(0.25) q[1];"}) {
    SCOPED_TRACE(tail);
    const auto circuit = qasm3::Importer::imports(start + tail);
    EXPECT_THROW(std::ignore = compiler.compile(circuit),
                 std::invalid_argument);
  }
  const auto circuit = qasm3::Importer::imports(
      start + "ry(0.25) q[1]; barrier q; h q[1]; h q[0]; h q[0]; h q[1];");
  EXPECT_TRUE(compiler.compile(circuit).validate().first);

  qc::QuantumComputation broadcast;
  broadcast.setName("broadcast");
  broadcast.addQubitRegister(2, "data");
  broadcast.addAncillaryRegister(1);
  broadcast.gphase(0.125);
  broadcast.cz(1, 2);
  auto grouped = broadcast;
  qc::QuantumComputation rotation(3);
  for (const auto q : {2U, 0U, 1U}) {
    broadcast.ry(0.25, q);
    rotation.ry(0.25, q);
  }
  grouped.emplace_back(rotation.asCompoundOperation());
  const auto output = compiler.compile(broadcast).toString();
  EXPECT_EQ(CustomCompiler(arch).compile(broadcast).toString(), output);
  EXPECT_EQ(output, compiler.compile(grouped).toString());
  ASSERT_THAT(output, ::testing::HasSubstr("@+ ry 0.25000 global\n"));
  EXPECT_LT(output.find("@+ cz "), output.find("@+ ry "));

  arch.nativeGates->local.insert(qc::RY);
  EXPECT_EQ(compiler.compile(broadcast).toString(), output);
}

TEST_F(NativeGateTest, LocalAndGlobalRotations) {
  arch.nativeGates->local.insert(qc::RY);
  qc::QuantumComputation circuit(4);
  circuit.ry(0.5, 0);
  circuit.ry(0.5, 1);
  auto expected = circuit;
  // The second visit to qubit 1 leaves qubit 2 in the broadcast.
  for (const auto q : {2U, 1U, 3U, 0U}) {
    circuit.ry(0.5, q);
  }
  expected.emplace_back<qc::StandardOperation>(qc::Targets{0, 1, 2, 3}, qc::RY,
                                               std::vector{0.5});
  for (auto* input : {&circuit, &expected}) {
    input->ry(0.25, 0);
    input->barrier();
    input->ry(0.25, 1);
    input->ry(0.25, 2);
    input->ry(0.25, 3);
    input->ry(0.75, 0);
  }
  const auto output = compiler.compile(circuit).toString();
  EXPECT_EQ(output, compiler.compile(expected).toString());
  EXPECT_THAT(output, ::testing::HasSubstr("@+ ry 0.50000 global\n"));
  EXPECT_THAT(output, ::testing::Not(::testing::HasSubstr("@+ ry 0.25000")));
}

TEST_F(NativeGateTest, InvalidParameters) {
  const auto inf = std::numeric_limits<double>::infinity();
  qc::QuantumComputation local(2);
  local.emplace_back<qc::StandardOperation>(0U, qc::RZ);
  qc::QuantumComputation wrapped(2);
  wrapped.emplace_back(local.asCompoundOperation());
  EXPECT_THROW(std::ignore = arch.nativeGates->validate(wrapped),
               std::invalid_argument);

  for (const auto& params :
       {std::vector{0.5}, std::vector{0.5, 0.2, 0.3},
        std::vector{0.5, std::numeric_limits<double>::quiet_NaN()}}) {
    qc::QuantumComputation rotation(2);
    rotation.emplace_back<qc::StandardOperation>(0U, qc::R, params);
    EXPECT_THROW(std::ignore = arch.nativeGates->validate(rotation),
                 std::invalid_argument);
  }

  qc::QuantumComputation global(2);
  global.emplace_back<qc::StandardOperation>(qc::Targets{0, 1}, qc::RY,
                                             std::vector{inf});
  EXPECT_THROW(std::ignore = arch.nativeGates->validate(global),
               std::invalid_argument);
  qc::QuantumComputation broadcast(2);
  broadcast.ry(inf, 0);
  broadcast.ry(inf, 1);
  EXPECT_THROW(std::ignore = arch.nativeGates->validate(broadcast),
               std::invalid_argument);
  qc::QuantumComputation compound(2);
  compound.emplace_back(broadcast.asCompoundOperation());
  EXPECT_THROW(std::ignore = arch.nativeGates->validate(compound),
               std::invalid_argument);
}

TEST_F(NativeGateTest, LocalRotations) {
  for (const auto width : {1U, 3U}) {
    qc::QuantumComputation local(width);
    local.rz(0.5, width - 1);
    const auto expected = compiler.compile(local).toString();
    qc::QuantumComputation wrapped(width);
    wrapped.emplace_back(local.asCompoundOperation());
    EXPECT_EQ(compiler.compile(wrapped).toString(), expected);
  }

  qc::QuantumComputation local(2);
  local.rz(0.5, 0);
  local.rz(0.5, 1);
  EXPECT_TRUE(compiler.compile(local).validate().first);

  qc::QuantumComputation global(2);
  global.emplace_back(local.asCompoundOperation());
  EXPECT_THROW(std::ignore = compiler.compile(global), std::invalid_argument);
}

TEST_F(NativeGateTest, ControlledGates) {
  qc::QuantumComputation cz(2);
  cz.cz(0, 1);
  EXPECT_TRUE(compiler.compile(cz).validate().first);

  auto selfCZ = cz;
  selfCZ.front()->setTargets({0});
  EXPECT_THROW(std::ignore = arch.nativeGates->validate(selfCZ),
               std::invalid_argument);

  qc::QuantumComputation cx(2);
  cx.cx(0, 1);
  EXPECT_THAT([&] { return RoutingAwareCompiler(arch).compile(cx); },
              ::testing::ThrowsMessage<std::invalid_argument>(
                  ::testing::HasSubstr("native gate: cx")));

  qc::QuantumComputation mixed(2);
  mixed.h(0);
  mixed.cx(0, 1);
  for (auto* definition : {&cx, &mixed}) {
    qc::QuantumComputation wrapped(2);
    wrapped.emplace_back(definition->asCompoundOperation());
    EXPECT_THAT([&] { return compiler.compile(wrapped); },
                ::testing::ThrowsMessage<std::invalid_argument>(
                    ::testing::HasSubstr("native gate: cx")));
  }

  qc::CompoundOperation controlled;
  controlled.addControl(qc::Control{0});
  controlled.emplace_back<qc::StandardOperation>(0, qc::H);
  controlled.emplace_back<qc::StandardOperation>(1, qc::H);
  qc::QuantumComputation wrapped(2);
  wrapped.emplace_back<qc::CompoundOperation>(std::move(controlled));
  EXPECT_THROW(std::ignore = arch.nativeGates->validate(wrapped),
               std::invalid_argument);

  for (const auto badControl : {true, false}) {
    qc::QuantumComputation invalid(2);
    invalid.emplace_back<qc::StandardOperation>(
        qc::Control{badControl ? 2U : 0U}, badControl ? 0U : 2U, qc::Z);
    EXPECT_THROW(std::ignore = arch.nativeGates->validate(invalid),
                 std::invalid_argument);
  }

  qc::QuantumComputation negativeCZ(2);
  negativeCZ.emplace_back<qc::StandardOperation>(
      qc::Control{0, qc::Control::Type::Neg}, 1, qc::Z);
  EXPECT_THAT([&] { return compiler.compile(negativeCZ); },
              ::testing::ThrowsMessage<std::invalid_argument>(
                  ::testing::HasSubstr("cz with negative control")));

  arch.nativeGates->cz = false;
  const auto imported = Architecture::fromString(arch.toString());
  ASSERT_TRUE(imported.nativeGates);
  EXPECT_EQ(imported.nativeGates->global, arch.nativeGates->global);
  EXPECT_EQ(imported.nativeGates->local, arch.nativeGates->local);
  EXPECT_THROW(std::ignore = RoutingAgnosticCompiler(imported).compile(cz),
               std::invalid_argument);
}

constexpr std::string_view strictRoutingAgnosticConfiguration = R"({
  "logLevel" : 1,
  "layoutSynthesizerConfig" : {
    "placerConfig" : {
      "useWindow" : true,
      "windowSize" : 10,
      "dynamicPlacement" : true
    },
    "routerConfig" : {
      "method" : "strict"
    }
  },
  "codeGeneratorConfig" : {
    "warnUnsupportedGates" : false
  }
})";
constexpr std::string_view strictRoutingAwareConfiguration = R"({
  "logLevel" : 1,
  "codeGeneratorConfig" : {
    "warnUnsupportedGates" : false
  },
  "layoutSynthesizerConfig" : {
    "placerConfig" : {
      "useWindow" : true,
      "windowMinWidth" : 4,
      "windowRatio" : 1.5,
      "windowShare" : 0.6,
      "method" : "astar",
      "deepeningFactor" : 0.6,
      "deepeningValue" : 0.2,
      "lookaheadFactor": 0.2,
      "reuseLevel": 5.0
    },
    "routerConfig" : {
      "method" : "strict"
    }
  }
})";
constexpr std::string_view relaxedRoutingAwareConfiguration = R"({
  "logLevel" : 1,
  "codeGeneratorConfig" : {
    "warnUnsupportedGates" : false
  },
  "layoutSynthesizerConfig" : {
    "placerConfig" : {
      "useWindow" : true,
      "windowMinWidth" : 4,
      "windowRatio" : 1.5,
      "windowShare" : 0.6,
      "method" : "astar",
      "deepeningFactor" : 0.6,
      "deepeningValue" : 0.2,
      "lookaheadFactor": 0.2,
      "reuseLevel": 5.0
    },
    "routerConfig" : {
      "method" : "relaxed",
      "preferSplit" : 0.0
    }
  }
})";
constexpr std::string_view fastRelaxedRoutingAwareConfiguration = R"({
  "logLevel" : 1,
  "codeGeneratorConfig" : {
    "warnUnsupportedGates" : false
  },
  "layoutSynthesizerConfig" : {
    "placerConfig" : {
      "useWindow" : true,
      "windowMinWidth" : 4,
      "windowRatio" : 1.5,
      "windowShare" : 0.6,
      "method" : "ids",
      "deepeningFactor" : 0.01,
      "deepeningValue" : 0.0,
      "lookaheadFactor": 0.4,
      "reuseLevel": 5.0
    },
    "routerConfig" : {
      "method" : "relaxed",
      "preferSplit" : 0.0
    }
  }
})";
#define COMPILER_TEST(test_name, compiler_type, config)                        \
  TEST(test_name##Test, ConstructorWithoutConfig) {                            \
    Architecture architecture(Architecture::fromFile(TEST_GRID_ARCHITECTURE)); \
    /* expected not to lead to a segfault */                                   \
    [[maybe_unused]] compiler_type compiler(architecture);                     \
  }                                                                            \
  class test_name##Test : public ::testing::TestWithParam<std::string> {       \
    compiler_type::Config config_;                                             \
    Architecture architecture_;                                                \
                                                                               \
  protected:                                                                   \
    qc::QuantumComputation circ_;                                              \
    compiler_type compiler_;                                                   \
    test_name##Test()                                                          \
        : config_(nlohmann::json::parse(config)),                              \
          architecture_(Architecture::fromFile(TEST_GRID_ARCHITECTURE)),       \
          compiler_(architecture_, config_) {}                                 \
    void SetUp() override { circ_ = qasm3::Importer::importf(GetParam()); }    \
  };                                                                           \
  /*=========================== END TO END TESTS ===========================*/ \
  TEST_P(test_name##Test, EndToEnd) {                                          \
    const auto& code = this->compiler_.compile(this->circ_);                   \
    EXPECT_TRUE(code.validate().first);                                        \
    /*===----------------------------------------------------------------===*/ \
    /* write code to a file with extension .naviz in a directory converted */  \
    std::filesystem::path inputFile(GetParam());                               \
    std::filesystem::path outputFile = inputFile.parent_path() / "converted" / \
                                       #test_name /                            \
                                       (inputFile.stem().string() + ".naviz"); \
    std::filesystem::create_directories(outputFile.parent_path());             \
    std::ofstream output(outputFile);                                          \
    output << code;                                                            \
    /*===----------------------------------------------------------------===*/ \
    double timeSum = 0;                                                        \
    const nlohmann::json stats = this->compiler_.getStatistics();              \
    for (const auto& [key, value] : stats.items()) {                           \
      if (key != "totalTime" && value.is_number()) {                           \
        timeSum += value.get<double>();                                        \
      }                                                                        \
    }                                                                          \
    EXPECT_GE(stats["totalTime"], timeSum);                                    \
  }                                                                            \
  /*========================================================================*/ \
  INSTANTIATE_TEST_SUITE_P(                                                    \
      test_name##TestWithCircuits,      /* Custom instantiation name */        \
      test_name##Test,                  /* Test suite name */                  \
      ::testing::Values(TEST_CIRCUITS), /* Parameters to test with */          \
      [](const ::testing::TestParamInfo<std::string>& pinfo) -> auto {         \
        const std::filesystem::path path(pinfo.param);                         \
        return path.stem().string();                                           \
      })
/*============================== INSTANTIATIONS ==============================*/
COMPILER_TEST(StrictRoutingAgnosticCompiler, RoutingAgnosticCompiler,
              strictRoutingAgnosticConfiguration);
COMPILER_TEST(StrictRoutingAwareCompiler, RoutingAwareCompiler,
              strictRoutingAwareConfiguration);
COMPILER_TEST(RelaxedRoutingAwareCompiler, RoutingAwareCompiler,
              relaxedRoutingAwareConfiguration);
COMPILER_TEST(FastRelaxedRoutingAwareCompiler, RoutingAwareCompiler,
              fastRelaxedRoutingAwareConfiguration);

// Tests that the bug described in issue
// https://github.com/munich-quantum-toolkit/qmap/issues/727 is fixed.
constexpr std::string_view architectureSpecification727 = R"({
  "version": 1,
  "name": "Architecture with one entanglement and one storage zone",
  "operation_duration": {"rydberg_gate": 0.36, "single_qubit_gate": 52, "atom_transfer": 15},
  "operation_fidelity": {"rydberg_gate": 0.995, "single_qubit_gate": 0.9997, "atom_transfer": 0.999},
  "qubit_spec": {"T": 1500000.0},
  "storage": [
    {"id": 0, "origin": [42, 30], "rows": 5, "columns": 10, "spacing": [3, 3]}
  ],
  "array_pairs": [
    {"id": 0, "arrays": [
      {"id": 1, "origin": [35, 67], "rows": 2, "columns": 4, "spacing": [12, 10]},
      {"id": 2, "origin": [37, 67], "rows": 2, "columns": 4, "spacing": [12, 10]}
    ]}
  ],
  "zones": [
    {"id": "zone_cz0", "role": "cz", "from": [30, 62], "to": [80, 82]}
  ],
  "aods": [{"id": 0, "rows": 100, "columns": 100, "spacing": 2}],
  "movement": {"max_speed": 30},
  "time": {"load": 1, "store": 1, "ry": 1, "rz": 1, "cz": 1, "unit": "us"},
  "distance": {"interaction": 10, "unit": "um"}
})";

TEST(RoutingAwareCompilerTest, Issue727) {
  qc::QuantumComputation circ(50);
  circ.cz(0, 3);
  const auto arch = Architecture::fromString(architectureSpecification727);
  RoutingAwareCompiler compiler(arch);
  const auto& code = compiler.compile(circ);
  EXPECT_TRUE(code.validate().first);
}

// Tests that the bug described in issue
// https://github.com/munich-quantum-toolkit/qmap/issues/792 is fixed.
constexpr std::string_view architectureSpecification792 = R"({
  "version": 1,
  "name": "Architecture with one entanglement and one storage zone",
  "operation_duration": {"rydberg_gate": 5, "single_qubit_gate": 10, "atom_transfer": 15},
  "operation_fidelity": {"rydberg_gate": 0.995, "single_qubit_gate": 0.9997, "atom_transfer": 0.999},
  "qubit_spec": {"T": 1500000.0},
  "storage": [
    {"id": 0, "origin": [15, 0], "rows": 2, "columns": 50, "spacing": [3, 3]}
  ],
  "array_pairs": [
    {"id": 0, "arrays": [
      {"id": 1, "origin": [5, 20], "rows": 1, "columns": 27, "spacing": [12, 10]},
      {"id": 2, "origin": [7, 20], "rows": 1, "columns": 27, "spacing": [12, 10]}
    ]}
  ],
  "zones": [
    {"id": "zone_cz0", "role": "cz", "from": [0, 17], "to": [320, 33]}
  ],
  "aods": [{"id": 0, "rows": 10, "columns": 10, "spacing": 2}],
  "movement": {"max_speed": 30},
  "time": {"load": 1, "store": 1, "ry": 1, "rz": 1, "cz": 1, "unit": "us"},
  "distance": {"interaction": 10, "unit": "um"}
})";

// this configuration was not used in the original issue. It purposefully
// deviates from the default by increasing the window size to fix issue 792.
constexpr std::string_view routingAwareConfiguration792 = R"({
  "layoutSynthesizerConfig" : {
    "placerConfig" : {
      "windowShare" : 1.0
    }
  }
})";

// the QASM file is reduced
constexpr std::string_view circuit792 = R"(OPENQASM 2.0;
include "qelib1.inc";
qreg q[64];
cz q[2],q[3];
cz q[6],q[7];
cz q[13],q[14];
cz q[15],q[16];
cz q[17],q[18];
cz q[19],q[20];
cz q[22],q[23];
cz q[24],q[25];
cz q[26],q[27];
cz q[28],q[29];
cz q[30],q[31];
cz q[35],q[36];
cz q[37],q[38];
cz q[39],q[40];
cz q[41],q[42];
cz q[44],q[45];
cz q[46],q[47];
cz q[48],q[49];
cz q[50],q[51];
cz q[52],q[53];
//============//
cz q[1],q[2];
cz q[3],q[13];
cz q[5],q[6];
cz q[7],q[17];
cz q[12],q[22];
cz q[14],q[15];
cz q[16],q[26];
cz q[18],q[19];
cz q[20],q[30];
cz q[23],q[24];
cz q[25],q[35];
cz q[27],q[28];
cz q[29],q[39];
cz q[34],q[44];
cz q[36],q[37];
cz q[38],q[48];
cz q[40],q[41];
cz q[42],q[52];
cz q[45],q[46];
cz q[49],q[50];
)";

TEST(RoutingAwareCompilerTest, Issue792) {
  const auto qc = qasm3::Importer::imports(circuit792.data());
  const auto arch = Architecture::fromString(architectureSpecification792);
  const auto config = nlohmann::json::parse(routingAwareConfiguration792);
  RoutingAwareCompiler compiler(arch, config);
  EXPECT_NO_THROW(std::ignore = compiler.compile(qc));
}

constexpr std::string_view architectureSpecificationGraphstate = R"({
  "version": 1,
  "name": "full_compute_store_architecture",
  "operation_duration": {"rydberg_gate": 0.36, "single_qubit_gate": 52, "atom_transfer": 15},
  "operation_fidelity": {"rydberg_gate": 0.995, "single_qubit_gate": 0.9997, "atom_transfer": 0.999},
  "qubit_spec": {"T": 1500000.0},
  "storage": [
    {"id": 0, "origin": [0, 0], "rows": 20, "columns": 100, "spacing": [3, 3]}
  ],
  "array_pairs": [
    {"id": 0, "arrays": [
      {"id": 1, "origin": [35, 67], "rows": 7, "columns": 20, "spacing": [12, 10]},
      {"id": 2, "origin": [37, 67], "rows": 7, "columns": 20, "spacing": [12, 10]}
    ]}
  ],
  "zones": [
    {"id": "zone_cz0", "role": "cz", "from": [30, 62], "to": [270, 132]}
  ],
  "aods": [{"id": 0, "rows": 100, "columns": 100, "spacing": 2}],
  "movement": {"max_speed": 30},
  "time": {"load": 1, "store": 1, "ry": 1, "rz": 1, "cz": 1, "unit": "us"},
  "distance": {"interaction": 10, "unit": "um"}
})";

constexpr std::string_view circuitGraphstate = R"(OPENQASM 3.0;
include "stdgates.inc";
qubit[20] q;
bit[20] c;
h q[0];
h q[1];
h q[2];
h q[3];
h q[4];
h q[5];
h q[6];
cz q[1], q[6];
cz q[4], q[6];
h q[7];
h q[8];
cz q[2], q[8];
h q[9];
cz q[2], q[9];
h q[10];
cz q[3], q[10];
h q[11];
cz q[5], q[11];
h q[12];
cz q[8], q[12];
h q[13];
cz q[0], q[13];
cz q[4], q[13];
h q[14];
cz q[0], q[14];
cz q[5], q[14];
h q[15];
cz q[1], q[15];
h q[16];
cz q[10], q[16];
cz q[15], q[16];
h q[17];
cz q[3], q[17];
cz q[9], q[17];
h q[18];
cz q[7], q[18];
cz q[11], q[18];
h q[19];
cz q[7], q[19];
cz q[12], q[19];)";

TEST(FastRoutingAwareCompilerTest, ImprovedLoadingStoring) {
  const auto qc = qasm3::Importer::imports(circuitGraphstate.data());
  const auto arch =
      Architecture::fromString(architectureSpecificationGraphstate);
  const RoutingAwareCompiler::Config config = {
      .layoutSynthesizerConfig =
          {.placerConfig = HeuristicPlacer::Config::createForMethod(
               HeuristicPlacer::Config::Method::IDS),
           .routerConfig = {.method =
                                IndependentSetRouter::Config::Method::RELAXED}},
      .codeGeneratorConfig = {.warnUnsupportedGates = false}};
  RoutingAwareCompiler compiler(arch, config);
  EXPECT_NO_THROW(std::ignore = compiler.compile(qc));
}
} // namespace na::zoned
