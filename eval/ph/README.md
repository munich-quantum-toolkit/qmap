# Photonic Subcircuit Compiler — Paper Evaluation

This directory holds the evaluation of MQT QMAP's photonic subcircuit compiler
(`mqt.qmap.ph`) for the journal article on loss-aware subcircuit compilation. It
samples virtual chips, compiles Haar-random target unitaries with the compiler
and with a fixed _baseline_ placement, simulates both with [Perceval], and
compares their coincidence rates and total variation distances (TVD).

It is **not part of the installed package.** `pip install mqt-qmap[photonics]`
ships only the compiler. The evaluation dependencies (Perceval, pandas,
matplotlib, openpyxl) are installed separately (see [Setup](#setup)). The
evaluation of the QCE 2026 paper is available on the `tforster/ph-qce26-eval`
branch.

## What lives where

| Path                        | Purpose                                                                       |
| --------------------------- | ----------------------------------------------------------------------------- |
| `hardware_model.py`         | Synthetic beam-splitter reflectivities (`generate_beam_splitter_matrix`).     |
| `random_unitary.py`         | Haar-random target unitaries (`get_haar_random_unitary`).                     |
| `baseline.py`               | Fixed dual-rail baseline placement the compiler is compared against.          |
| `perceval_simulation.py`    | Perceval chip construction, lossy simulation, and figures of merit.           |
| `evaluation.py`             | Baseline compilation and simulation of one compiled placement.                |
| `data_collection.py`        | Checkpointed sweep over setups, virtual chips, unitaries, and phase errors.   |
| `results.py`                | Result storage of a run directory and its reports (CSV, Markdown, Excel).     |
| `plots.py`                  | Standard figures of a run.                                                    |
| `collect.py`                | Command-line entry point to run or resume a sweep.                            |
| `summarize.py`              | Rebuild the reports of a run directory from `raw.csv`.                        |
| `benchmark_compile_time.py` | Repeat compilations of finished sweeps sequentially to measure compile times. |
| `data_collection.ipynb`     | Notebook to configure, run, and inspect a sweep.                              |
| `tests/`                    | Tests for the evaluation code (run via `nox -s evaluation`).                  |

### Relationship to the compiler

The dependency boundary is one-way: the code here imports from `mqt.qmap.ph`,
never the reverse. The compiler takes measured hardware parameters and a target
unitary and returns the phases to program the chip. Everything specific to the
simulation and the figures of merit lives here.

`eval/ph` is a scripts directory, not an importable package, so its modules
import each other **by bare name** (e.g.
`from evaluation import simulate_placement`). Python adds the directory of a
script to `sys.path`, so the scripts run from any working directory. Run the
notebook from inside `eval/ph`. The tests' `conftest.py` adds `eval/ph` to
`sys.path`.

## Setup

The evaluation dependencies are declared as the `evaluation`
[dependency group](https://peps.python.org/pep-0735/) in the project's
`pyproject.toml`. Install them together with a build of the compiler:

```console
uv sync --python 3.14 --group evaluation
```

The results of the journal article were produced with Perceval 1.3.1 and PyTorch
2.14.1.

## Running the evaluation tests

The evaluation tests are not part of the default CI run, since they require
Perceval and the simulations are slow. Run them on demand:

```console
nox -s evaluation
```

This builds the compiler, installs the `evaluation` group, and runs
`pytest eval/ph/tests`.

## Reproducing the journal results

A sweep consists of _work units_. One work unit is one combination of setup,
virtual chip, target unitary, and repeat. It compiles the proposed placement and
the baseline once and simulates both at every phase-error level. The phase noise
reuses the same standard-normal draw at every level, so differences between
levels only reflect the noise strength. All seeds derive from `--seed` and the
key of the work unit, so the results do not depend on the execution order or on
`--workers`.

The defaults of `collect.py` reproduce the main simulation of the article: the
setups 24/2 to 48/8, 10 virtual chips per chip size with input and output
transmissions drawn from `Uniform(0.7, 1)` and normalized to a best port of 1,
beam-splitter reflectivities with the statistics of Belenos, 10 target unitaries
with 3 repeats each, phase errors of 0, 15, and 30 mrad, and fixed routing
phases:

```console
uv run --group evaluation eval/ph/collect.py --run-dir eval/ph/results/belenos --workers 8
```

The influence of the routing losses uses the reflectivity statistics of a second
device and, for both devices, all phases outside the computation zone optimized:

```console
uv run --group evaluation eval/ph/collect.py --run-dir eval/ph/results/belenos_free --routing-phases free --workers 8
uv run --group evaluation eval/ph/collect.py --run-dir eval/ph/results/second_device --reflectivity-stats 0.552 0.038 0.019 --workers 8
uv run --group evaluation eval/ph/collect.py --run-dir eval/ph/results/second_device_free --reflectivity-stats 0.552 0.038 0.019 --routing-phases free --workers 8
```

The compile times are measured separately on an otherwise idle machine. The
script repeats compilations of the finished sweeps one after the other on a
single thread and checks that each reproduces the stored fidelity loss:

```console
uv run --group evaluation eval/ph/benchmark_compile_time.py \
    --runs eval/ph/results/belenos eval/ph/results/belenos_free \
    eval/ph/results/second_device eval/ph/results/second_device_free \
    --out eval/ph/results/compile_time_benchmark
```

Rerunning `collect.py` with the same arguments resumes an interrupted run.
Raising `--num-chips`, `--num-unitaries`, or `--repeats`, or adding setups or
phase errors in an existing run directory only computes the missing work units.
`collect.py` refuses to continue a run directory with a different seed, hardware
model, or optimizer configuration. See `collect.py --help` for all options.

### Run directory

After every finished work unit, the CSV files and `summary.md` are rewritten
atomically. `results.xlsx` and `plots/` are refreshed at most once a minute and
when a run ends.

| File                   | Content                                                                                     |
| ---------------------- | ------------------------------------------------------------------------------------------- |
| `summary.md`           | Report with progress, overview per setup and phase error, per-chip tables, and plots.       |
| `results.xlsx`         | Sheets with overview, per-chip and raw results, chips, configuration, and plots.            |
| `plots/*.png`          | Coincidence rate and TVD over the phase error, and the gain per chip.                       |
| `summary.csv`          | Mean and standard deviation of every metric per setup and phase error, with relative gains. |
| `summary_per_chip.csv` | The same per chip, with the mean transmissions of the chip.                                 |
| `raw.csv`              | One row per setup, chip, unitary, repeat, and phase error.                                  |
| `units/*.npz`          | Per work unit: target unitary, compiled phases, ports, routes, and phase noise.             |
| `chips.json`           | Reflectivities and transmissions of every sampled chip.                                     |
| `config.json`          | Sweep configuration, timestamps, package versions, and Git commit.                          |

[Perceval]: https://perceval.quandela.net
