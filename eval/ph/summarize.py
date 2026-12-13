# Copyright (c) 2023 - 2026 Chair for Design Automation, TUM
# Copyright (c) 2025 - 2026 Munich Quantum Software Company GmbH
# All rights reserved.
#
# SPDX-License-Identifier: MIT
#
# Licensed under the MIT License

"""Regenerate summary.csv, summary_per_chip.csv, and summary.md of a run directory from raw.csv.

Example::

    uv run --group evaluation eval/ph/summarize.py eval/ph/results/belenos
"""

from __future__ import annotations

import argparse

from results import write_reports


def main() -> None:
    """Parse the command line and rewrite the reports."""
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("run_dirs", nargs="+", help="Run directories to summarize.")
    for run_dir in parser.parse_args().run_dirs:
        write_reports(run_dir)
        print(f"Updated reports in {run_dir}")


if __name__ == "__main__":
    main()
