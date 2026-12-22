# Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
# Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
# All rights reserved.
#
# SPDX-License-Identifier: MIT
#
# Licensed under the MIT License

"""End-to-end tests for the public compiler entry point ``compile_subcircuit``.

These exercise the full routing + phase-optimization pipeline through the public
API using only ``torch``, so they run in CI. What is checked here is the
compiler's *logic*: that it converges on ideal hardware (the returned phases
realize the target unitary, i.e. the fidelity loss is ~0), that its routing
decision is correct (observable in the returned ports), and that it is
deterministic.
"""

from __future__ import annotations

import math

import pytest

torch = pytest.importorskip("torch")

from mqt.qmap.ph import CompilationResult, OptimizationConfig, compile_subcircuit
from mqt.qmap.ph.unitary_to_phase_compilation import build_unitary_selected_columns_from_components, fidelity_loss


def _reproducible_unitary(dim: int, seed: int) -> torch.Tensor:
    """Construct a reproducible ``dim x dim`` unitary target.

    The Q factor of a seeded complex Gaussian is unitary, which is all these
    tests need; the specific distribution is irrelevant.

    Args:
        dim: Dimension of the unitary.
        seed: Seed for the generator, for reproducibility.

    Returns:
        A ``(dim, dim)`` complex unitary tensor.
    """
    gen = torch.Generator().manual_seed(seed)
    z = torch.randn(dim, dim, generator=gen, dtype=torch.complex128)
    q, _ = torch.linalg.qr(z)
    return q


class TestCompileSubcircuitEndToEnd:
    """End-to-end tests of ``compile_subcircuit`` on ideal hardware."""

    @staticmethod
    def test_realizes_ideal_target(ideal_bs_chip4, ones_transmissions_chip4) -> None:
        """On ideal hardware the compiled phases realize a realizable 2x2 target (loss ~ 0).

        ``loss`` is the fidelity loss of the returned phases against the target,
        so a near-zero loss is a genuine functional statement that the whole
        pipeline (routing + optimization) produced phases that realize the
        target - not merely that it ran.
        """
        target = _reproducible_unitary(2, seed=1)
        torch.manual_seed(0)
        result = compile_subcircuit(
            beam_splitter_reflectivities=ideal_bs_chip4,
            input_transmissions=ones_transmissions_chip4,
            output_transmissions=ones_transmissions_chip4,
            target_unitary=target,
            config=OptimizationConfig(max_iterations=200),
        )
        assert isinstance(result, CompilationResult)
        # Ideal 4-mode hardware realizes any 2x2 target; the optimizer reaches ~1e-6.
        assert result.loss < 1e-3

    @staticmethod
    def test_result_structure(ideal_bs_chip4, ones_transmissions_chip4) -> None:
        """``compile_subcircuit`` returns well-formed phases and ports."""
        target = _reproducible_unitary(2, seed=2)
        chip_dim = len(ones_transmissions_chip4)
        target_dim = int(target.shape[0])

        torch.manual_seed(0)
        result = compile_subcircuit(
            beam_splitter_reflectivities=ideal_bs_chip4,
            input_transmissions=ones_transmissions_chip4,
            output_transmissions=ones_transmissions_chip4,
            target_unitary=target,
            config=OptimizationConfig(max_iterations=50),
        )

        # phases: chip_dim**2 finite floats.
        assert len(result.phases) == chip_dim**2
        assert all(isinstance(p, float) and math.isfinite(p) for p in result.phases)

        # ports: correct lengths, in range, distinct inputs.
        assert len(result.input_ports) == target_dim // 2
        assert len(result.output_ports) == target_dim
        assert all(0 <= p < chip_dim for p in result.input_ports)
        assert all(0 <= p < chip_dim for p in result.output_ports)
        assert len(set(result.input_ports)) == len(result.input_ports)

        # loss and compute time are sensible.
        assert math.isfinite(result.loss)
        assert result.loss >= 0.0
        assert result.compute_time >= 0.0

    @staticmethod
    def test_deterministic_with_seed(ideal_bs_chip4, ones_transmissions_chip4) -> None:
        """Identical inputs and torch seed produce identical phases and ports."""
        target = _reproducible_unitary(2, seed=3)

        def run() -> CompilationResult:
            torch.manual_seed(0)
            return compile_subcircuit(
                beam_splitter_reflectivities=ideal_bs_chip4,
                input_transmissions=ones_transmissions_chip4,
                output_transmissions=ones_transmissions_chip4,
                target_unitary=target,
                config=OptimizationConfig(max_iterations=50),
            )

        first = run()
        second = run()
        assert first.phases == second.phases
        assert first.input_ports == second.input_ports
        assert first.output_ports == second.output_ports


class TestCompileSubcircuitInputValidation:
    """The public entry point rejects malformed dimensions and characterization data."""

    @staticmethod
    def test_short_output_transmissions_raises(ideal_bs_chip4, ones_transmissions_chip4) -> None:
        """A too-short output-transmission vector raises instead of being silently accepted."""
        target = _reproducible_unitary(2, seed=1)
        with pytest.raises(ValueError, match="output_transmissions must have length"):
            compile_subcircuit(
                beam_splitter_reflectivities=ideal_bs_chip4,
                input_transmissions=ones_transmissions_chip4,
                output_transmissions=ones_transmissions_chip4[:-1],
                target_unitary=target,
            )

    @staticmethod
    def test_negative_transmission_raises(ideal_bs_chip4, ones_transmissions_chip4) -> None:
        """A negative transmission raises instead of becoming a NaN edge cost."""
        target = _reproducible_unitary(2, seed=1)
        bad = [*ones_transmissions_chip4[:-1], -0.1]
        with pytest.raises(ValueError, match=r"input_transmissions values must be finite and in \[0, 1\]"):
            compile_subcircuit(
                beam_splitter_reflectivities=ideal_bs_chip4,
                input_transmissions=bad,
                output_transmissions=ones_transmissions_chip4,
                target_unitary=target,
            )

    @staticmethod
    def test_short_beam_splitter_vector_raises(ideal_bs_chip4, ones_transmissions_chip4) -> None:
        """A too-short beam-splitter vector raises a clear error, not an incidental IndexError."""
        target = _reproducible_unitary(2, seed=1)
        with pytest.raises(ValueError, match="beam_splitter_reflectivities must have length"):
            compile_subcircuit(
                beam_splitter_reflectivities=ideal_bs_chip4[:-1],
                input_transmissions=ones_transmissions_chip4,
                output_transmissions=ones_transmissions_chip4,
                target_unitary=target,
            )

    @staticmethod
    def test_non_square_target_raises(ideal_bs_chip4, ones_transmissions_chip4) -> None:
        """A non-square target matrix raises."""
        target = torch.zeros((2, 3), dtype=torch.complex128)
        with pytest.raises(ValueError, match="square 2D matrix"):
            compile_subcircuit(
                beam_splitter_reflectivities=ideal_bs_chip4,
                input_transmissions=ones_transmissions_chip4,
                output_transmissions=ones_transmissions_chip4,
                target_unitary=target,
            )

    @staticmethod
    def test_odd_dimension_target_raises(ideal_bs_chip4, ones_transmissions_chip4) -> None:
        """An odd-dimensioned target (no dual-rail pairing) raises."""
        target = torch.eye(3, dtype=torch.complex128)
        with pytest.raises(ValueError, match="positive even number"):
            compile_subcircuit(
                beam_splitter_reflectivities=ideal_bs_chip4,
                input_transmissions=ones_transmissions_chip4,
                output_transmissions=ones_transmissions_chip4,
                target_unitary=target,
            )

    @staticmethod
    def test_real_dtype_target_raises(ideal_bs_chip4, ones_transmissions_chip4) -> None:
        """A real-dtype target raises (a unitary must be complex)."""
        target = torch.eye(2, dtype=torch.float64)
        with pytest.raises(ValueError, match="complex dtype"):
            compile_subcircuit(
                beam_splitter_reflectivities=ideal_bs_chip4,
                input_transmissions=ones_transmissions_chip4,
                output_transmissions=ones_transmissions_chip4,
                target_unitary=target,
            )

    @staticmethod
    def test_target_larger_than_chip_raises(ideal_bs_chip4, ones_transmissions_chip4) -> None:
        """A target wider than the chip raises."""
        target = _reproducible_unitary(6, seed=1)  # target_dim 6 > chip_dim 4
        with pytest.raises(ValueError, match="must be smaller than chip dimension"):
            compile_subcircuit(
                beam_splitter_reflectivities=ideal_bs_chip4,
                input_transmissions=ones_transmissions_chip4,
                output_transmissions=ones_transmissions_chip4,
                target_unitary=target,
            )


def _loss_with_best_output_phases(unitary: torch.Tensor, target: torch.Tensor) -> float:
    """Return the fidelity loss after the best phase on each output row.

    The best phase aligns each row overlap with the real axis, so the trace
    overlap becomes the sum of the absolute row overlaps.
    """
    row_overlaps = (target.conj() * unitary).sum(dim=1)
    return 1.0 - (row_overlaps.abs().sum() ** 2 / target.shape[1] ** 2).item()


def test_odd_zone_entry_realizes_even_target_columns() -> None:
    """Photons that enter the zone on odd modes realize the even target columns.

    The routing region has lossless bars, so the photons stay on their ports 1
    and 3 and enter the zone on its second and fourth mode. The computation
    zone is ideal and realizes any target.
    """
    bs: list[float] = []
    for layer in range(8):
        bs += ([0.1, 0.1] if layer < 4 else [0.5, 0.5]) * (4 if layer % 2 == 0 else 3)
    target = _reproducible_unitary(4, seed=10)
    torch.manual_seed(0)
    result = compile_subcircuit(bs, [0.0, 1.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0], [1.0] * 4 + [0.5] * 4, target)

    assert result.input_ports == [1, 3]
    assert result.output_ports == [0, 1, 2, 3]
    assert result.loss < 1e-5
    grid = torch.tensor(result.phases, dtype=torch.float64).reshape(8, 8).T
    unitary = build_unitary_selected_columns_from_components(8, torch.tensor(bs), grid, result.input_ports)
    assert _loss_with_best_output_phases(unitary[result.output_ports], target[:, ::2]) < 1e-5


@pytest.mark.parametrize("dtype", [torch.complex64, torch.complex128])
@pytest.mark.parametrize("exclude_corners", [False, True])
@pytest.mark.parametrize("steps", [0, 3])
def test_returned_phases_reproduce_loss(dtype: torch.dtype, exclude_corners: bool, steps: int) -> None:
    """The programmed phases, output phases, and physical ports reproduce the reported loss."""
    target = _reproducible_unitary(2, seed=11).to(dtype)
    bs = torch.tensor([0.4, 0.6] * 6, dtype=torch.float64)
    result = compile_subcircuit(
        bs.tolist(),
        [0.2, 1.0, 0.9, 1.0],
        [0.2, 0.2, 1.0, 1.0],
        target,
        OptimizationConfig(max_iterations=steps, exclude_edge_phase_shifters=exclude_corners),
    )
    grid = torch.tensor(result.phases, dtype=torch.float64).reshape(4, 4).T
    unitary = build_unitary_selected_columns_from_components(4, bs, grid, result.input_ports, exclude_corners)
    output_phases = torch.exp(1j * torch.tensor(result.output_phases, dtype=torch.float64)).unsqueeze(1)
    measured_loss = fidelity_loss(output_phases * unitary[result.output_ports], target[:, ::2])
    assert len(result.output_phases) == len(result.output_ports)
    assert result.loss == pytest.approx(measured_loss.item(), abs=1e-12)
    assert result.loss == pytest.approx(
        _loss_with_best_output_phases(unitary[result.output_ports], target[:, ::2]), abs=1e-12
    )


@pytest.mark.parametrize("field", ["input_transmissions", "output_transmissions", "beam_splitter_reflectivities"])
@pytest.mark.parametrize("value", [float("nan"), float("inf"), -0.1, 1.1])
def test_invalid_characterization_values(field: str, value: float) -> None:
    """All characterization vectors reject non-finite or out-of-range values."""
    values = {
        "beam_splitter_reflectivities": [0.5] * 12,
        "input_transmissions": [1.0] * 4,
        "output_transmissions": [1.0] * 4,
    }
    values[field][0] = value
    with pytest.raises(ValueError, match=f"{field} values must be finite"):
        compile_subcircuit(
            values["beam_splitter_reflectivities"],
            values["input_transmissions"],
            values["output_transmissions"],
            torch.eye(2, dtype=torch.complex128),
        )


def test_target_must_leave_routing_space() -> None:
    """A full-chip target is outside the subcircuit compiler's supported geometry."""
    with pytest.raises(ValueError, match="must be smaller than chip dimension"):
        compile_subcircuit([0.5] * 12, [1.0] * 4, [1.0] * 4, torch.eye(4, dtype=torch.complex128))


@pytest.mark.parametrize(
    ("inputs", "outputs", "port", "start"),
    [
        ([1.0, 0.1, 0.1, 0.1], [0.9, 0.9, 1.0, 1.0], 2, 2),
        ([1.0, 0.1, 0.0, 0.0], [0.0, 1.0, 1.0, 0.0], 1, 1),
        ([1.0, 0.0, 0.0, 0.0], [0.9, 0.9, 1.0, 1.0], 0, 0),
    ],
)
def test_unreachable_preferred_ports(inputs: list[float], outputs: list[float], port: int, start: int) -> None:
    """With only bars, retry both rails before giving up on a higher-transmission window."""
    result = compile_subcircuit(
        [0.0] * 6 + [0.5] * 6,
        inputs,
        outputs,
        torch.eye(2, dtype=torch.complex128),
        OptimizationConfig(max_iterations=0),
    )
    assert result.input_ports == [port]
    assert result.output_ports == [start, start + 1]


@pytest.mark.parametrize("blocked_input", [False, True])
def test_fully_blocked_chip_raises(blocked_input: bool) -> None:
    """Zero-transmission hardware fails with a routing diagnostic and no log warning."""
    with pytest.raises(ValueError, match="No route with nonzero transmission"):
        compile_subcircuit(
            [0.5] * 12,
            [0.0 if blocked_input else 1.0] * 4,
            [1.0 if blocked_input else 0.0] * 4,
            torch.eye(2, dtype=torch.complex128),
            OptimizationConfig(max_iterations=0),
        )


@pytest.mark.parametrize("weight", [0.0, -0.5, 1.5])
def test_invalid_routing_cross_weight_raises(weight: float) -> None:
    """A cross weight outside ``(0, 1]`` is rejected before routing."""
    with pytest.raises(ValueError, match="routing_cross_weight must be in"):
        compile_subcircuit(
            [0.5] * 12,
            [1.0] * 4,
            [1.0] * 4,
            torch.eye(2, dtype=torch.complex128),
            OptimizationConfig(routing_cross_weight=weight),
        )


@pytest.mark.parametrize("weight", [-0.001, float("nan"), float("inf")])
def test_invalid_routing_lateness_weight_raises(weight: float) -> None:
    """A negative or non-finite lateness weight is rejected before routing."""
    with pytest.raises(ValueError, match="routing_lateness_weight must be finite"):
        compile_subcircuit(
            [0.5] * 12,
            [1.0] * 4,
            [1.0] * 4,
            torch.eye(2, dtype=torch.complex128),
            OptimizationConfig(routing_lateness_weight=weight),
        )


def test_overflowing_routing_lateness_weight_raises() -> None:
    """A finite lateness weight whose routing cost overflows is rejected before routing."""
    with pytest.raises(ValueError, match="routing_lateness_weight=1e\\+308 is too large"):
        compile_subcircuit(
            [0.5] * 12,
            [1.0] * 4,
            [1.0] * 4,
            torch.eye(2, dtype=torch.complex128),
            OptimizationConfig(routing_lateness_weight=1e308),
        )


def test_routing_search_limit_reaches_router() -> None:
    """The compiler passes its routing search limit to the router."""
    with pytest.raises(ValueError, match="routing_search_limit must be positive, got 0"):
        compile_subcircuit(
            [0.5] * 12,
            [1.0] * 4,
            [1.0] * 4,
            torch.eye(2, dtype=torch.complex128),
            OptimizationConfig(routing_search_limit=0),
        )
