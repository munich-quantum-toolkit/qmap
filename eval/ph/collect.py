# Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
# Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
# All rights reserved.
#
# SPDX-License-Identifier: MIT
#
# Licensed under the MIT License

"""Run or resume a checkpointed data-collection sweep.

Example::

    uv run --group evaluation eval/ph/collect.py --run-dir eval/ph/results/belenos --workers 8

The defaults reproduce the main simulation of the journal article: all eight
setups on 24 and 48 modes, 10 virtual chips per chip size with the beam-splitter
statistics of Belenos, and fixed routing phases.

Rerunning the same command after an interruption continues where it stopped.
Raising --num-chips, --num-unitaries, --repeats, adding --setups or
--phase-errors in an existing run directory only computes the missing units.
"""

from __future__ import annotations

import argparse

from data_collection import CollectionConfig, Setup, collect

from mqt.qmap.ph.routing_to_phases import ROUTING_PHASES
from mqt.qmap.ph.subcircuit_compilation import OptimizationConfig


def _setup(text: str) -> Setup:
    num_modes, target_dim = (int(part) for part in text.split(":"))
    return Setup(num_modes=num_modes, target_dim=target_dim)


def main() -> None:
    """Parse the command line and run the sweep."""
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--run-dir", required=True, help="Output directory; an existing run is resumed.")
    parser.add_argument(
        "--setups",
        nargs="+",
        type=_setup,
        default=[_setup(f"{modes}:{target}") for target in (2, 4, 6, 8) for modes in (24, 48)],
        help="MODES:TARGET pairs (default: 24:2 48:2 24:4 48:4 24:6 48:6 24:8 48:8).",
    )
    parser.add_argument("--phase-errors", nargs="+", type=float, default=[0.0, 0.015, 0.03])
    parser.add_argument("--num-chips", type=int, default=10, help="Virtual chips per chip size.")
    parser.add_argument("--num-unitaries", type=int, default=10, help="Target unitaries per setup.")
    parser.add_argument("--repeats", type=int, default=3, help="Compilations per (chip, unitary).")
    parser.add_argument("--seed", type=int, default=42, help="Base seed.")
    parser.add_argument("--workers", type=int, default=1, help="Parallel worker processes.")
    parser.add_argument("--transmission-low", type=float, default=0.7, help="Transmissions ~ Uniform(low, 1).")
    parser.add_argument("--no-input-losses", action="store_true")
    parser.add_argument("--no-output-losses", action="store_true")
    parser.add_argument("--ideal-beam-splitters", action="store_true")
    parser.add_argument("--lr", type=float, default=0.01)
    parser.add_argument("--max-iterations", type=int, default=1000)
    parser.add_argument("--threshold", type=float, default=1e-6)
    parser.add_argument(
        "--reflectivity-stats",
        nargs=3,
        type=float,
        default=[0.478, 0.009, 0.005],
        metavar=("MEAN", "STD", "PAIR_DIFF"),
        help="Statistics of the sampled reflectivities (default: Belenos; second device: 0.552 0.038 0.019).",
    )
    parser.add_argument(
        "--routing-phases",
        choices=ROUTING_PHASES,
        default="fixed",
        help="Phases of the MZIs outside the computation zone: fixed to BAR/CROSS (default), common phase "
        "trained, or both phases trained starting from BAR/CROSS.",
    )
    args = parser.parse_args()

    config = CollectionConfig(
        setups=tuple(args.setups),
        phase_errors=tuple(args.phase_errors),
        num_chips=args.num_chips,
        num_unitaries=args.num_unitaries,
        repeats_per_unitary=args.repeats,
        base_seed=args.seed,
        consider_input_losses=not args.no_input_losses,
        consider_output_losses=not args.no_output_losses,
        ideal_beam_splitters=args.ideal_beam_splitters,
        transmission_low=args.transmission_low,
        reflectivity_stats=tuple(args.reflectivity_stats),
        optimization=OptimizationConfig(
            lr=args.lr,
            threshold=args.threshold,
            max_iterations=args.max_iterations,
            routing_phases=args.routing_phases,
        ),
    )
    collect(config, args.run_dir, workers=args.workers, log=lambda line: print(line, flush=True))


if __name__ == "__main__":
    main()
