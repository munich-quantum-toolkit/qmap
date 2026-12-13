# Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
# Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
# All rights reserved.
#
# SPDX-License-Identifier: MIT
#
# Licensed under the MIT License

"""Measure compilation times under controlled conditions.

The sweeps run many compilations in parallel, often next to other load, so their wall-clock times are
not comparable between runs. This script repeats selected compilations of finished sweeps one after
the other in a single process with one thread, and checks that each reproduces the stored fidelity
loss, so the timed compilation is exactly the one of the sweep.

Example::

    uv run --group evaluation eval/ph/benchmark_compile_time.py \
        --runs eval/ph/results/belenos eval/ph/results/belenos_free \
        eval/ph/results/second_device eval/ph/results/second_device_free \
        --out eval/ph/results/compile_time_benchmark

Run it on an otherwise idle machine.
"""

from __future__ import annotations

import argparse
import json
import pathlib
import platform
import time

import numpy as np
import pandas as pd
import torch
from data_collection import CollectionConfig
from evaluation import compile_baseline
from results import load_unit_arrays, package_versions, timestamp

from mqt.qmap.ph.subcircuit_compilation import compile_subcircuit


def benchmark_run(run_dir: pathlib.Path, num_chips: int, unitary: int, repeat: int) -> list[dict]:
    """Time the proposed and the baseline compilation of the selected units of one run."""
    meta = json.loads((run_dir / "config.json").read_text())
    config = CollectionConfig.from_dict(meta["config"])
    chips = {(c["num_modes"], c["chip_index"]): c for c in json.loads((run_dir / "chips.json").read_text())}
    rows = []
    for setup in config.setups:
        for chip_index in range(num_chips):
            key = (setup.num_modes, setup.target_dim, chip_index, unitary, repeat)
            arrays = load_unit_arrays(run_dir, key)
            chip = chips[setup.num_modes, chip_index]
            target = torch.as_tensor(arrays["target_unitary"])
            torch_seed = int(arrays["seeds"][2])

            torch.manual_seed(torch_seed)
            start = time.perf_counter()
            proposed = compile_subcircuit(
                beam_splitter_reflectivities=chip["beam_splitter_reflectivities"],
                input_transmissions=chip["input_transmissions"],
                output_transmissions=chip["output_transmissions"],
                target_unitary=target,
                config=config.optimization,
            )
            proposed_time = time.perf_counter() - start
            # run_work_unit seeds once and then compiles the proposed placement and the baseline in turn.
            start = time.perf_counter()
            baseline = compile_baseline(
                target, chip["beam_splitter_reflectivities"], setup.num_modes, config.optimization
            )
            baseline_time = time.perf_counter() - start

            for name, result, stored in (
                ("proposed", proposed.loss, arrays["proposed_fidelity_loss"]),
                ("baseline", baseline.loss, arrays["baseline_fidelity_loss"]),
            ):
                if not np.isclose(result, float(stored), rtol=0, atol=1e-12):
                    msg = f"{run_dir.name} {key}: {name} loss {result} differs from the stored {float(stored)}."
                    raise RuntimeError(msg)

            rows.append({
                "run": run_dir.name,
                "num_modes": setup.num_modes,
                "target_dim": setup.target_dim,
                "chip_index": chip_index,
                "unitary_index": unitary,
                "repeat": repeat,
                "routing_phases": config.optimization.routing_phases,
                "proposed_compile_time_s": proposed_time,
                "baseline_compile_time_s": baseline_time,
            })
            print(
                f"{run_dir.name} {setup.num_modes}/{setup.target_dim} chip {chip_index}: "
                f"proposed {proposed_time:.2f} s, baseline {baseline_time:.2f} s",
                flush=True,
            )
    return rows


def main() -> None:
    """Benchmark the given runs and write the times and the environment to ``--out``."""
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--runs", nargs="+", type=pathlib.Path, required=True)
    parser.add_argument("--out", type=pathlib.Path, required=True)
    parser.add_argument("--num-chips", type=int, default=10, help="Chips per setup (unitary and repeat fixed).")
    parser.add_argument("--unitary", type=int, default=0)
    parser.add_argument("--repeat", type=int, default=0)
    args = parser.parse_args()

    torch.set_num_threads(1)
    args.out.mkdir(parents=True, exist_ok=True)
    meta = {
        "created": timestamp(),
        "runs": [str(run) for run in args.runs],
        "num_chips": args.num_chips,
        "unitary": args.unitary,
        "repeat": args.repeat,
        "threads": 1,
        "machine": {"platform": platform.platform(), "processor": platform.processor()},
        "versions": package_versions(),
    }
    (args.out / "config.json").write_text(json.dumps(meta, indent=2) + "\n")

    rows = [row for run in args.runs for row in benchmark_run(run, args.num_chips, args.unitary, args.repeat)]
    times = pd.DataFrame(rows)
    times.to_csv(args.out / "times.csv", index=False, float_format="%.6g")
    summary = (
        times
        .groupby(["run", "num_modes", "target_dim"])[["proposed_compile_time_s", "baseline_compile_time_s"]]
        .agg(["mean", "std"])
        .round(3)
    )
    summary.to_csv(args.out / "summary.csv")
    print(summary.to_string())


if __name__ == "__main__":
    main()
