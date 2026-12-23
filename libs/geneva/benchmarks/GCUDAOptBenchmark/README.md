# GCUDAOptBenchmark

A GPU-accelerated multi-algorithm comparison benchmark for the Geneva optimization library.
Runs one or more Geneva optimization algorithms (EA, GSA, Swarm, CGD) against a set of
mathematical benchmark functions, with all fitness evaluations offloaded to a CUDA GPU.
Produces per-run and summary CSV files for offline analysis.

---

## What it does

For each configured algorithm entry and each repetition the benchmark:

1. Creates a fresh algorithm instance from the appropriate Geneva factory and its JSON
   config file.
2. Creates a `GFunctionIndividual` seeded with the chosen benchmark function.
3. Calls `optimize()`. Every generation the algorithm submits the population to the unified
   courtier batch consumer (`Gem::Courtier::Batch::GBatchConsumerT`, the SAME one example cuda-worker
   uses), which evaluates all individuals in one bulk, runtime-compiled kernel launch and returns
   the fitness values to the algorithm without invoking the CPU-side `evaluate()`.
4. The runner reads the final fitness, the iteration count and the termination reason from the
   algorithm after each run, and times the run's `optimize()`.
5. After all repetitions of one algorithm tag, mean and standard deviation are computed
   with `Gem::Common::standardDeviation`.
6. Results are written to CSV files (see [Output](#output)).

The consumer and the `GGenevaInitializer` are set up once in `main()` and
shared across all algorithm runs, avoiding the repeated consumer-teardown problem that
would arise if each run used its own `GOptimizer` instance.

---

## Prerequisites

| Requirement | Version |
|-------------|---------|
| Geneva library (built) | ≥ 2.0.0-beta1 |
| CMake | ≥ 4.0 |
| GCC or Clang | GCC ≥ 15 or Clang ≥ 22 (C++23) |
| Boost | ≥ 1.90 (program_options, json) |

The benchmark itself builds with an ordinary C++ toolchain — it does **not** require the CUDA
language at build time. The evaluations run through the batch consumer of
`gemfony-courtier` and its CUDA backend, which a CUDA toolkit enables. The benchmark always evaluates
through this consumer; it has no option for another one. The example function-gpu evaluates the same
individual with the same kernel and can run on the CPU (`--consumer threads`) or compare the two
(`parity_check_n` in its `GFunctionGPUGeneral.json`). The kernel is chosen at run time in `config/GCUDABackend.json`, so no
compute-capability list needs editing.

---

## Building

The benchmark is built as part of the `benchmarks-geneva` target (and the default build) when
benchmarks are enabled and the CUDA backend is built, that is, when a CUDA toolkit was found.

```bash
# From an existing out-of-source Geneva build directory:
make GCUDAOptBenchmark -j$(nproc)

# Or build the full benchmark suite:
make benchmarks-geneva -j$(nproc)
```

To enable the benchmark suite in a fresh Geneva build, pass
`-DGEM_BUILD_BENCHMARKS=TRUE` to CMake.

---

## Running

The binary must be launched from the directory that contains the `config/` subdirectory
(i.e., the source directory of this benchmark), because all config paths are relative.

```bash
cd /path/to/geneva/benchmarks/geneva/GCUDAOptBenchmark
/path/to/build/benchmarks/geneva/GCUDAOptBenchmark/GCUDAOptBenchmark \
    [--config config/GCUDAOptBenchmark.json]
```

`--config` / `-c` selects the top-level JSON config file.
Default: `config/GCUDAOptBenchmark.json`. `--help` lists the options.

---

## Configuration

### Top-level config: `config/GCUDAOptBenchmark.json`

The file is read through `Gem::Common::GParserBuilder`, the same configuration facility the rest of
Geneva uses, so it is created with defaults if absent. Every key is an object that holds its value
under `value` (the `comment` and `default` beside it are written for the reader and not read back);
a flat entry such as `"n_runs": 30` is refused with an error that names the key. Two entries of the
default file in full:

```json
{
    "n_runs": {
        "comment": [
            "The number of independent runs per algorithm entry"
        ],
        "default": 30,
        "value": 30
    },
    "algo_mnemonics": {
        "comment": [
            "Algorithm mnemonics, one per entry: ea, gsa, swarm, gd or cgd"
        ],
        "default": ["ea", "gsa", "swarm"],
        "value": ["ea", "gsa", "swarm"]
    }
}
```

The set of algorithms to compare is described by three equal-length, parallel string arrays — the
`i`-th element of each defines one algorithm entry. The keys, with the values of the default file:

| Key | Type | Default | Description |
|-----|------|---------|-------------|
| `benchmark_function` | string | `"PARABOLA"` | Name of the objective function (see [Supported functions](#supported-functions)) |
| `n_runs` | integer | `30` | Number of independent optimization runs per algorithm tag |
| `n_dimensions` | integer | `10` | Parameter-space dimensionality passed to `GFunctionIndividual` |
| `individual_config` | string | `"config/GFunctionIndividual.json"` | Path to `GFunctionIndividual` JSON config (relative to CWD) |
| `output_dir` | string | `"."` | Directory for output CSV files; created automatically if absent |
| `algo_tags` | string array | `["ea_default", "gsa_default", "swarm_default"]` | Free labels used in output file names and the summary table, one per algorithm entry |
| `algo_mnemonics` | string array | `["ea", "gsa", "swarm"]` | Algorithm types, one per entry: `"ea"`, `"gsa"`, `"swarm"`, `"gd"` or `"cgd"` |
| `algo_config_files` | string array | `["config/GEvolutionaryAlgorithm.json", "config/GGeneralizedSimulatedAnnealing.json", "config/GSwarmAlgorithm.json"]` | Paths to the algorithm-specific JSON configs (relative to CWD), one per entry |

The three `algo_*` arrays must all have the same length; the benchmark aborts with a diagnostic if
they do not.

### Algorithm configs

Each algorithm entry points to its own JSON config file. The provided defaults are:

| File | Algorithm | Key tuning parameters |
|------|-----------|----------------------|
| `config/GEvolutionaryAlgorithm.json` | Evolutionary Algorithm | `population/size`, `population/n_parents`, `max_iterations`, `max_stall_iterations` |
| `config/GGeneralizedSimulatedAnnealing.json` | Generalized Simulated Annealing | `n_chains`, `qv`, `qa`, `cooling`, `max_iterations`, `max_stall_iterations` |
| `config/GSwarmAlgorithm.json` | Swarm Algorithm | `neighborhoods/count`, `max_iterations`, `max_stall_iterations` |
| `config/GConjugateGradientDescent.json` | Conjugate Gradient Descent | `n_starting_points`, `max_iterations` |
| `config/GFunctionIndividual.json` | Individual | Parameter bounds and adaptor settings |

Termination is controlled per algorithm via `max_iterations` (hard upper bound) and
`max_stall_iterations` (convergence proxy: stops when the best fitness has not improved for
this many consecutive iterations).

### Supported functions

The `benchmark_function` key must match one of the `SolverFunction` enum names, spelled exactly as in C++, from
`GFunctionIndividual`:

| Name | Description |
|------|-------------|
| `PARABOLA` | Simple sum of squares; global minimum at origin |
| `NOISY_PARABOLA` | (cos(‖x‖²)+2)·‖x‖²: a parabola with a cosine overlay of local optima; deterministic |
| `ROSENBROCK` | Banana-shaped valley; challenging for gradient-free methods |
| `ACKLEY` | Many local minima; tests global search ability |
| `RASTRIGIN` | Highly multimodal; large number of local minima |
| `SCHWEFEL` | Deceptive function; global minimum far from local minima |
| `SALOMON` | Concentric rings of local minima |
| `NEG_PARABOLA` | Negated parabola (maximization test) |
| `ACKLEY_CANONICAL` | Canonical Ackley parametrisation |
| `GRIEWANK` | Widely distributed local minima |
| `LEVY` | Irregular oscillatory surface |
| `STYBLINSKI_TANG` | Multiple asymmetric minima |
| `ELLIPSOID` | Ill-conditioned quadratic; tests anisotropic search |
| `MICHALEWICZ` | Steep ridges and valleys; dimension-dependent difficulty |
| `ZAKHAROV` | Unimodal but with a non-separable coupling term |

---

## Output

Two CSV file types are written to `outputDir` at the end of the run.

### Raw per-run CSV

One file per algorithm tag:
```
raw_<tag>_<function>_<YYYYMMDD_HHMMSS>.csv
```

Columns:

| Column | Description |
|--------|-------------|
| `run_index` | 0-based run number |
| `algorithm_tag` | Value of `tag` from the config |
| `function` | Benchmark function name |
| `nDims` | Parameter dimension |
| `final_fitness` | Best fitness found at termination |
| `iterations` | Number of iterations executed |
| `wall_time_s` | Wall-clock time from `optimize()` start to end |
| `termination_reason` | `MAX_ITERATIONS`, `STALL_THRESHOLD`, `QUALITY_THRESHOLD` or `UNKNOWN` |
| `target_reached` | `1` if a quality threshold was set and reached, else `0` |

### Summary CSV

One file covering all algorithm tags:
```
summary_<YYYYMMDD_HHMMSS>.csv
```

Columns: `algorithm_tag`, `function`, `nDims`, `nRuns`,
`mean_fitness`, `sigma_fitness`, `mean_iterations`, `sigma_iterations`,
`mean_wall_time_s`, `sigma_wall_time_s`, `success_rate`.

`sigma_*` is the sample standard deviation across the `nRuns` repetitions.
`success_rate` is the fraction of runs that terminated via `target_reached`
(non-zero only when `qualityTermination/thresholdActive` is set to `true`
in the algorithm config).

A human-readable summary table is also printed to stdout at the end of the run.

---

## Architecture

```
GCUDAOptBenchmarkMain.cpp   (C++23, compiled by GCC)
  main() — parses config, creates GGenevaInitializer, builds a
           Gem::Courtier::Batch::GBatchConsumerT<GGenome, double> + GFunctionGPUMarshaller
           and registers it as the process consumer (GConsumerRegistry)
           (the SAME batch consumer example cuda-worker uses), runs
           GAlgorithmBenchmarkRunner, writes output via GBenchmarkResultWriter.
           No CUDA code is compiled at build time.

GFunctionGPUMarshaller.hpp   (of the example examples/05-gpu/function-gpu)
  GFunctionGPUMarshaller — a Gem::Geneva::GGenomeMarshallerT marshaller: packs a batch of
           GFunctionIndividuals into a row-major device buffer, passes the benchmark function id
           (read from the batch) as the opaque problem constant, and completes each individual
           with its device-computed fitness.

kernels/function_eval.cu     (of the same example, copied beside the program)
  The evaluation kernel, loaded and compiled at RUN TIME (NVRTC for CUDA) by the consumer's
           backend. One thread per individual; it repeats the 15 functions
           of GBenchmarkFunctions.hpp (funcId 0..14), which the individual's evaluate() uses:
           NVRTC does not find that header. The test GBenchmarkKernelTests compares the two. An edit
           of the kernel needs a build, which copies it beside the program, and no compiler run.

GAlgorithmBenchmarkRunner.hpp/.cpp   (C++23, CUDA-agnostic)
  GAlgorithmBenchmarkRunner — drives the nested run loop; creates algorithms
           via Geneva factories (not GOptimizer, to avoid repeated consumer teardown);
           parses the benchmark-function name (or id) and calls standardDeviation
           for aggregation.

GBenchmarkResultWriter.hpp/.cpp
  Static CSV and stdout writer.

GBenchmarkRunResult.hpp
  Plain data structs: GBenchmarkRunResult (one run), GAlgorithmBenchmarkResult
           (aggregated over N runs), TerminationReason enum and its
           names (gem_enum_names()).
```

### Consumer lifecycle

`GGenevaInitializer` is constructed once in `main()` and lives for the duration of
the process. The `GBatchConsumerT` is registered as the single process consumer
(`GConsumerRegistry`) once, before any optimization starts. Algorithm instances are
created per-run via Geneva factories (`GOptimizationAlgorithmFactoryT<…>`) and
route all evaluations through that already-registered process consumer.
This avoids the double-teardown problem that arises when multiple `GOptimizer` instances
each try to release the process consumer on destruction.

---

## Adding a new algorithm

1. Verify that Geneva ships the algorithm, so that
   `GOptimizationAlgorithmFactoryT<GTheAlgorithm>` builds it.
2. Add a `case` to `GAlgorithmBenchmarkRunner::makeAlgorithm()` in
   `GAlgorithmBenchmarkRunner.cpp` with a new mnemonic string.
3. Add a config file in `config/` and append a matching triple to the
   `algo_tags` / `algo_mnemonics` / `algo_config_files` arrays in
   `config/GCUDAOptBenchmark.json` (keep the three arrays equal-length).

## Adding a new benchmark function

1. Add the function implementation to `GBenchmarkFunctions.hpp` under a new
   `FUNC_*` integer constant and a corresponding `case` in `Benchmarks::eval()`.
2. Add the same formula, id and `case` to the kernel, `kernels/function_eval.cu` of the example
   function-gpu. Without them every candidate fails with a NaN.
3. Ensure the `SolverFunction` enum in `GFunctionIndividual.hpp` has a matching
   entry at the same integer position, so that `demoFunction()` returns the
   correct `funcId` for the kernel.
4. Use the new `SolverFunction` name as the `benchmark_function` value in the
   top-level config.
