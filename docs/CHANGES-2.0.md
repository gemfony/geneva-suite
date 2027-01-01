# Major changes in Geneva 2.0 (migrating from 1.11 "Hendaye")

Geneva 2.0 "Puente de Santiago" is a ground-up redesign, so it is a single large
breaking change relative to the 1.x series (last stable: 1.11 "Hendaye"). It is being
stabilized through the 2.0.0 betas. This file collects the **behavioral,
source- and serialization-breaking** changes you need in order to port existing code,
configuration files or checkpoints. The high-level rationale and build prerequisites
are in `CHANGES` and `INSTALL`; this file is the practical upgrade guide.

> **Checkpoints and binary archives from 1.11 (or earlier) no longer load.** The
> individual model, the serialization layout and the stored value representation all
> changed. This is a clean break: re-run optimizations from scratch. JSON
> configuration files are *not* binary and are covered case-by-case below.

---

## 1. Toolchain and build

- **C++23 is now required** (was C++20). Minimum compilers: **GCC ≥ 15** or
  **Clang ≥ 22**, the versions Ubuntu 26.10 ships. The build pins `CMAKE_CXX_STANDARD=23` and
  rejects anything lower, and the exported CMake package advertises `cxx_std_23`, so **downstream
  consumers of the `Geneva::` targets are compiled as C++23 too**. A C++20-only toolchain can no
  longer build or link against Geneva.
- **Boost ≥ 1.90** with the compiled components JSON, ProgramOptions and Process; the
  distribution's packages suffice where they are that new (Ubuntu 26.10), a Boost of one's own is
  optional (INSTALL, "Compiling Boost"); **CMake ≥ 4.0**; **Catch2 v3** for the tests.
- **Boost.Regex and Boost.Atomic are no longer required.** Nothing in the collection used them;
  the compiled Boost components a build needs are JSON, ProgramOptions and Process, and the
  installed package and `common`'s link line no longer name the two.
- **CUDA (optional) raised to ≥ 13.3, and now gated on the device too.** CUDA code (the
  CUDA examples/benchmark, the CUDA RNG backend, the CUDA backend of the batch consumer) is enabled only when
  *both* the toolkit *and* the installed driver support CUDA ≥ 13.3; otherwise CUDA is
  auto-disabled with a warning and the rest of Geneva still builds. Escape hatches:
  `SKIPALLCUDA=1` / `-DGEM_SKIP_CUDA=ON` (no CUDA); `FORCECUDA=1` /
  `-DGEM_FORCE_CUDA=ON` (bypass the *driver* check for build farms/CI, still
  requiring the 13.3 toolkit).
- **A CUDA build starts on machines without an NVIDIA driver.** The CUDA backend loads the
  driver library (`libcuda.so.1`) when it is first used, instead of linking it, so a program
  built with CUDA runs everywhere and uses the GPU where there is one; the CUDA toolkit's
  libraries (NVRTC, cudart, cuRAND) remain link dependencies.
- **A GPU kernel with several threads per item gets one block per item** (behaviour change):
  the launch uses `parallelWorkPerItem()` threads per block, so the kernel can join an item's
  parts in a fixed order instead of with atomics; `block_x` of `GCUDABackend.json` applies to one
  thread per item only. The keys `block_y`, `block_z`, `grid_x`, `grid_y`, `grid_z`, which no
  backend used, are removed; a file that still names them is refused.
- **Random numbers come from the CPU unless the GPU is chosen** (behaviour change): the key
  `gpu_random_numbers` of `GOptimizer.json` or `--gpu_random_numbers` moves the server's to the GPU,
  clients stay on the CPU; in code, `Gem::Hap::setUseGpuRandomNumbers(true)` before the first draw.
- **The source tree's libraries live under `libs/`** (`libs/<library>/{include,src,...}`),
  no longer under `projects/`. Include paths (`geneva/...`, `courtier/...`) are unchanged;
  scripts or build files that named `projects/` must follow.
- **Container images.** `containers/geneva/` builds an image with a complete, tested and
  installed Geneva (CPU, or with `--cuda`), with Podman or Docker.
- **Processors:** 64-bit **x86-64** or **AArch64** (both first-class). SIMD (AVX2/NEON)
  and a CUDA GPU are used when present but never required.
- **Build and test hygiene changed in ways a 1.11 build script will notice.** Builds are
  **out-of-source only** — `scripts/build.sh` (was `prepareBuild.sh`) refuses to run inside the
  checkout, so a script that configured in place must be pointed at a separate build directory. The
  **installed header set is self-contained**: a consumer includes from the install prefix
  only and never reaches back into the source tree, so an install directory is now a
  complete SDK. And the **test suite is registered with CTest in full and sized by
  label** — every test carries one of S / M / L / XL, measured, and a subset is chosen with
  `ctest -LE` rather than by rebuilding with a different CMake flag; the flags that used to
  hide whole groups of tests behind an always-false option are gone, so those tests simply
  run. `INSTALL` names the sizes and the commands.
- **`scripts/build.sh` reads `scripts/genevaConfig.gcfg` first, then your `.gcfg`**, which overrides
  what it sets: a run without a `.gcfg` builds what `genevaConfig.gcfg` says (its built-in settings,
  which differed, e.g. no MPI consumer, are gone), and a `.gcfg` may hold only what differs. The
  presets it writes hold the same settings as its `cmake` call and use the preset schema 10.
- **The build type is `CMAKE_BUILD_TYPE` alone** (`build.sh` passes `BUILDMODE` as it). The second
  name `GEM_BUILD_TYPE` (1.11: `GENEVA_BUILD_TYPE`) is refused with a message naming the
  replacement; a build directory configured with it is configured again
  (`build.sh <gcfg> --clean`). The build type `Sanitize` is gone: it was a second way to a
  ThreadSanitizer build, which `SANITIZER="thread"` (`GEM_SANITIZER=thread`) with `BUILDMODE="Debug"`
  makes, the way the gate and verification scripts know.
- **A direct `cmake` call has the defaults of `genevaConfig.gcfg`**: a Debug build with tests,
  examples and benchmarks, the MPI consumer when MPI and its launcher are found, installed below
  `/opt/geneva` (it was Release, without examples, benchmarks and MPI, below `/usr/local`). Every
  switch is declared once, with its help text, and shows in `cmake -L` and IDEs. The MPI consumer
  (`BUILDMPICONSUMER`, `GEM_BUILD_WITH_MPI_CONSUMER`) is `auto` (the default: built when MPI for C++
  and, with tests, its launcher are found, else the configure says why not), `on` (required) or
  `off`, like the CUDA backend; 0 and 1 are still read as off and on.
- **The minimum versions of Boost, the compilers and CUDA are written once**, in
  `CMakeModules/GemRequirements.cmake`; `common/GGlobalDefines.hpp` (with the Boost check of a program
  that includes it) is generated from `GGlobalDefines.hpp.in` into the build tree and installed as
  before.
- **Four build targets and one option are gone**, each a second way to what remains: `clean-cmake`
  (use `scripts/build.sh <gcfg> --clean`), `install_gemfony-build-all` (`make gemfony-build-all`,
  then `cmake --install <build>`), the short targets `common`, `dietrich`, `hap`, `courtier` and
  `geneva` (the library targets `gemfony-common` ... `gemfony-geneva`, or `core` for all), and the
  option `GENEVA_UPDATE_CONFIGS` with its target `geneva_update_configs` (every program that owns a
  configuration writes it anew into the build tree at each build).
- **The sources configure with CMake 4.5**; `SECOND_CMAKE` in the `.gcfg` names a second `cmake` (e.g. the newest), with which the test `ConfigureWithSecondCMake` configures them too.
- **Move-only callables are `Gem::Common::GMoveOnlyFunctionT<signature>`** (`common/GMoveOnlyFunctionT.hpp`), also in `GLauncherT::setConsumer()` and `OptimizationSteps::prepare` / `user_options`: it is `std::move_only_function` where the standard library has it, and an own type where it has none (libc++), so that the collection builds with either.
- **Geneva builds and passes its tests against libc++ on Linux**, as an option for checking portability (the recommended choice on Linux stays the default, libstdc++, with gcc and with clang): `STDLIB="libc++"` in `genevaConfig.gcfg` (`GEM_STDLIB`, clang only; Boost and Catch2 compiled against the same libc++, INSTALL "Building against libc++ on Linux"); where libc++ lacks a facility (`std::atomic<std::shared_ptr>`, `std::chrono::parse`, an exact `std::to_chars`/`std::from_chars` of `long double`, `std::views::enumerate`), the feature-test macro selects an own implementation, and code names `Gem::Common::enumerate()` instead of `std::views::enumerate`; programs export their symbols in a libc++ build; `Gem::Common::Record::parseTimeStamp()` reads a time stamp a `GCsvSink` wrote; `LINKEREXTRAFLAGS` now reaches shared libraries and modules too.
- **macOS: a port is prepared, not supported.** Linux is the supported and tested system. The code builds and its tests pass against libc++, the standard library of macOS, on Linux; it has not been built or tested on macOS, and parts specific to macOS are known to be missing (the file names of modules, the tools some tests call). A configure on macOS warns (INSTALL).

## 2. Defining a problem (the individual model)

- **The tree of parameter objects is gone.** `GParameterSet` and the whole
  `GParameterBase` / `GParameterT` / `GConstrainedDoubleObject` / `GDoubleCollection` /
  `GParameterObjectCollection` hierarchy (each node carrying its own adaptor) has been
  removed and replaced by a single **flat genome**.
- **`GOptimizableEntity` is gone; `GGenome` is the hierarchy root.** The two were a
  one-child pair -- the abstract category root and its only derivative -- with the root
  declaring a matrix of typed virtuals that the genome implemented. They are now one
  class. *Migration:* replace every `GOptimizableEntity` with `GGenome`; the include
  `geneva/genome/GOptimizableEntity.hpp` becomes `geneva/genome/GGenome.hpp`. The
  surrounding types follow (`GGenomeFactory`, …). Checkpoints written before this change do not load:
  the entity slice no longer travels under its own archive tag.
- **An individual's constraints are added, not registered** (a behaviour change):
  `GGenome::addConstraint()` appends a constraint, `clearConstraints()` removes them; several are
  combined by the individual's setting `constraint_combiner_policy` (`MULTIPLY_INVALID`, the default,
  or `ADD_INVALID`). Before, a second `registerConstraint()` replaced the first without a word. A
  constraint derives from `Genome::GConstraint`; `Genome::GConstraintCombiner` (`addConstraint()`,
  `setCombinerPolicy()`) combines a group by a policy of its own. *Migration:* `registerConstraint`
  becomes `addConstraint`; `GPreEvaluationValidityCheckT<GGenome>` and `GGenomeConstraint` become
  `GConstraint`; `GCheckCombinerT<GGenome>` with `addCheck()` becomes `GConstraintCombiner` with
  `addConstraint()`; `GValidityCheckContainerT` is gone; the headers `GMultiConstraintT.hpp`,
  `GGenomeMultiConstraint.hpp` and `GIndividualMultiConstraint.hpp` become `GConstraint.hpp`.
  A constraint whose level is NaN counts as violated by the largest double.
- **A factory hook with the wrong signature does not compile.** A problem's `applyConfig` or
  `finalize` that `GIndividualFactoryT` cannot call as `static void applyConfig(<problem> &, const
  Config &)` or `static void finalize(const Config &)` (a forgotten parameter, a missing `static`)
  is refused with the expected signature; before, it was taken for a hook left out and never called.
- **Author a problem by subclassing `GGenome`** (typically via the CRTP helper
  `GGenomeT<derived_type>`). Build a flat, fixed-structure array of double / float / int32 /
  bool values once in the constructor with `GGenomeBuilder` (`add<double>(n, Genome::Bounds{lo, hi})`,
  `add<std::int32_t>`, `add<bool>`, …; section 7 has the calls) and install it with `setGenome()`.
  Read values by position via `parameterValues<T>()` / `fpParameterValues()`.
- **A genome with structure puts its parameters into named containers** (new; a flat genome needs
  none of it, and no existing call changes). `GGenomeBuilder::addContainer("hidden")` returns a
  `GContainerHandle`, which adds parameters with the same `add<T>` calls and containers of its own.
  `evaluate()` reads a container and those it holds by its path
  (`parameterValues<double>(Genome::ContainerPath{"output/bias"})`), the adaption file addresses
  it under `containers`, and a configuration in code with `GAdaptionConfig::forContainer()`. The tree
  is part of the layout's content id, equality and archives, so the wire sends a layout again exactly
  when its tree changes. Checkpoints written before this change do not load.
- **The architecture view is gone; a genome's structure lies in its containers.** `Genome::GGenomeArchitecture`
  and `Genome::GGridArchitecture` (header `geneva/genome/GGenomeArchitecture.hpp`),
  `Individuals::GNeuralNetworkArchitecture` and `GNeuralNetworkIndividual::makeArchitecture()` are removed.
  `GNeuralNetworkIndividual` keeps the weights of each layer in a container, `layer0` (the input layer) to
  the output layer. *Migration:* put each part of a structured genome into a container and read it with
  `parameterValues<T>(Genome::ContainerPath{...})` instead of offsets into `fpParameterValues()`.
- **A problem class registers itself for checkpoints and the network.** `GGenomeT<derived_type>`
  registers the class under its `class_name`, which every class derived from it now declares (a
  compile-time check names the line); the `GEM_REGISTER_ARCHIVABLE` line of a problem class goes. A class
  template builds one `class_name` per instantiation with `Gem::Common::templateClassName<"Name",
  N>()`. Two problem classes with one `class_name` end the program at start-up, naming both; a run
  whose first individual is not registered ends at its start with the missing line.
  `GEM_REGISTER_ARCHIVABLE` stays for the classes of the other hierarchies (algorithms, monitors,
  constraints) and, harmless, in a module's glue. *Migration:* delete the line, give the class a
  `class_name` of its own. Checkpoints written before this change do not load: an individual's
  archive tag was its fully qualified C++ name and is now its `class_name`.
- **Parameter values are read under names that say what they do.** The `streamline` family
  is renamed, and the readers return their values. *Migration:* `streamline<T>(vec, am)`
  becomes `vec = parameterValues<T>(am)`; `streamlineInto(dst, am)` becomes
  `copyParameterValuesTo(std::span(dst, n), am)` (the same count returned; a span too short is
  refused); `streamlineFP(vec, am)` becomes
  `vec = fpParameterValues(am)`; `streamlineFPInternal(vec, am)` becomes
  `vec = internalFpValues(am)`, or one of the spans `internalDoubleValues()` /
  `internalFloatValues()` where neither activity filtering nor the float channel matters. The
  writers are renamed too (the table "Reading and writing a genome" in section 7). The private
  virtual channel functions behind them (`streamline_`, `assignValueVector_`,
  `countParameters*_`, `boundaries_`, `getVarVal_*_`, `streamlineInternal_`,
  `assignValueVectorInternal_`) are gone: the public templates choose the channel at compile
  time, so an individual cannot override how values are read or written.
- **A channel the genome does not have is refused.** `parameterValues<T>()` for a type of which
  the genome has no parameter (e.g. `float` on a genome of doubles) throws, naming the counts of
  the four channels, instead of returning an empty vector that `evaluate()` then indexed.
  *Migration:* code that reads every channel generically asks `countParameters<T>()` first. For a
  genome of fixed size the checked accessor `parameterValues<T, N>()` returns a `std::array<T, N>`
  (`auto const [x, y] = this->parameterValues<double, 2>();`) and throws if the genome does not have
  exactly N parameters of type T.
- **Fitness hook changed: override `std::vector<double> evaluate() const`** — a virtual member
  returning the raw fitness values (size 1 for a single-criterion problem, one entry per
  criterion otherwise) — **in place of `double fitnessCalculation()`**, which has been
  removed from the base and every individual. `evaluate()` *returns* the results (it
  sets no fitness itself); the framework applies the feasibility / policy / PROCESSED
  pass. A multi-criterion problem populates every criterion from the one returned vector.
  *Migration:* replace `double fitnessCalculation()` with
  `std::vector<double> evaluate() const` returning the raw vector.
- **The genome is pure data; mutation lives on the algorithm.** Adaptors are no longer
  attached to parameters, and the problem knows nothing of them. An adapting algorithm (the EA)
  takes its **adaption file** with it, `-a "ea(adaption=mut.json)"` (or the key `algorithms`, or
  `GOptimizer::addAlgorithm(mnemonic, files)`): rules per value type and per label
  (`OA::GAdaptionRules`), resolved for the genome when the run starts. In code a typed algorithm
  object takes a `GAdaptionConfig` (`OA::makeAdaptionConfig(genome)` and the fluent API) with
  `setAdaptionConfig()`, or the rules of a file with `setAdaptionRules()`; `OA::GStandaloneAdaptor`
  adapts a genome without an algorithm. An adapting algorithm with **no** configuration derives the
  default from the genome (`OA::defaultAdaptionConfig()`) and logs that it does; a configuration
  that leaves an active group without an adaptor is refused at the start. Gone, each a second way to
  the same result: `GOptimizer::registerAdaptionConfig([mnemonic,] cfg)` with its registry,
  `addAlgorithm(mnemonic, cfg)` and `addAlgorithm(mnemonic, settings_file, cfg)`, the algorithm
  base's `setAdaptionConfig()` / `hasAdaptionConfig()` (they stay on `GParentChildAlgorithm`), the problem's
  hook `GGenomeFactory::getAdaptionConfig()` with the individuals' `buildAdaptionConfig()` /
  `getAdaptionConfig()`, and the mutation keys of the individuals' files (`sigma*`, `ad_prob*`,
  `delta*`, `use_bi_gaussian`, `adaption_threshold`; the Mona Lisa's `loc_*`).
  *Migration:* move such keys into an adaption file (the files Geneva ships for its individuals lie
  in `libs/geneva/adaption/`, installed into `adaption/` below the data prefix) and name it with
  the algorithm; a program with an algorithm object sets the configuration on it.
- **The adaptors take their numbers as named settings.** `gauss()`, `biGauss()`, `int32Gauss()` and
  `flip()` take one aggregate each, `GaussSettings`, `BiGaussSettings`, `Int32GaussSettings`,
  `FlipSettings`, whose fields carry the library defaults: `gauss({.sigma = 0.1})`. The positional
  overloads are gone, and `OA::AdaptionDefaults` with them (`defaultAdaptionConfig(genome, gauss,
  flip)` takes the aggregates). The probabilities are spelled out: `adaption_probability`,
  `adaption_probability_rate`, `min_adaption_probability`, `max_adaption_probability`; an adaption
  file has the same keys. A sigma (and a bi-Gauss delta) is a fraction of the parameter's range.
  The start sigma of `GaussSettings` is 0.1 (it was 0.025), also in the adaption files of
  `GFunctionIndividual`, `GExternalEvaluatorIndividual`, `GLineFitIndividual` and the project template:
  measured on test functions with 2 to 40 parameters, the EA reaches the global minimum of a function
  with many local ones far more often. The start width of int32 groups follows; with about 20 int32
  parameters of own widths 0.025 did somewhat better. `biGauss()` keeps 0.025. *Migration:* `.sigma = 0.025`,
  or `"sigma": { "value": 0.025 }`, gives the former width.
  *Migration:* `gauss(s, ss, lo, hi, p)` becomes `gauss({.sigma = s, .sigma_sigma = ss,
  .min_sigma = lo, .max_sigma = hi, .adaption_probability = p})`.
- **A given self-adaption rate is used; one left out is chosen by the algorithm.** A rate
  (`sigma_sigma`, and `sigma_sigma1`, `sigma_sigma2`, `sigma_delta` of `biGauss()`) is a number or
  automatic: `OA::AUTOMATIC` in place of the number in `gauss()`, `biGauss()`, `int32Gauss()` (a
  `Gem::Common::GNumberOrAuto`), `"auto"` in a configuration file. Under the EA's default
  `step_control` `SELF_ADAPT_SCALED` every given rate was replaced by one computed rate; it is now
  used as written by every algorithm that self-adapts per group (EA under `SELF_ADAPT` and
  `SELF_ADAPT_SCALED`, a loaded algorithm, `GStandaloneAdaptor`). An automatic rate gets the
  number used before: the dimension-scaled rate under `SELF_ADAPT_SCALED` (`learning_rate_c` acts on
  it only), 0.2 otherwise and on int32 groups; the start of a run states it. A given rate of 0 keeps the
  width fixed: a Gauss sigma rose by one unit in the last place with every changed value, so that a
  float one grew in a long run. Several Gauss groups with an
  automatic rate no longer use such a number under `SELF_ADAPT_SCALED`: see the next entry. The derived default
  (`OA::defaultAdaptionConfig()`) and the rates of the adaption files shipped with the individuals,
  the quickstart and the examples are automatic, so a program that gives no rate searches as before. Under `ONE_FIFTH` /
  `CSA` a log line counts the given rates the global step width does not use, and a bi-Gauss group,
  which neither self-adapted nor followed it, is refused. `GAdaptionConfig::setStepControl()`,
  `getStepControl()`, `setLearningRateConstant()` and `getLearningRateConstant()` are gone (the EA
  overwrote them at every start; the mode is the EA's `step_control`), and
  `applyScaledSelfAdaptionRate(c)` takes the constant. *Migration:* a configuration file written
  earlier keeps its numbers, which now count as given; write `"auto"` for the former behaviour.
- **The EA learns the step widths of several groups from the steps taken** (a behaviour change, under
  `SELF_ADAPT_SCALED` with automatic rates and at least two Gauss groups): derandomized self-adaption, as
  published by Hansen, Arnold and Auger (2015, Algorithm 3). A width changes with the length
  of the step a child really made, and all groups of a child share one random step factor; before, each
  width changed at random by itself, and from about 20 parameters with own widths on the search no longer
  converged. One group for all parameters and given rates search as before. A `learning_rate_c` that is not
  above 0 is refused. *Migration:* none; for the former rule, `GAdaptionConfig::applyScaledSelfAdaptionRate(c)`
  with your `learning_rate_c` as `c` (1 by default) writes its rates as given numbers.
- **An integer or bool changes with the probability 1/n by default** (a behaviour change of every algorithm that
  adapts). `adaption_probability` of `GaussSettings`, `Int32GaussSettings` and `FlipSettings` is a number or
  automatic, and automatic by default (`OA::AUTOMATIC`, `"auto"` in an adaption file): 1/n for int32 and
  bool groups, n the number of all adapted values of the genome, of every type; 1 for double and float groups, as
  before. The start of a run states the value. A changed
  integer moves by 1 at least, so with the former default of 1 every child changed all integers, and ten
  integers with ten values each were practically never solved; with the former 0.05 a genome of 100 bools or
  more did not get near its optimum. The adaption file of `GMetaOptimizerProgramIndividual` has the
  automatic value for its integers. *Migration:* `.adaption_probability = 1.`
  gives the former behaviour of `int32Gauss()`, 0.05 that of `flip()`.
- **An adaption probability that adapts itself has a lower bound by default** (behaviour change).
  `min_adaption_probability` of all adaptors is a number or automatic, and automatic by default: 0.1/n where
  an `adaption_probability_rate` above 0 is given, with the same n. With the former 0 the probability fell
  to nothing in a stagnation, and an iteration took up to a thousand times as long. The start of a run states
  the bound, and warns where 0 is given. *Migration:* none; code that reads the field takes
  `min_adaption_probability.valueOr(0.)`.
- **The post-optimizer changes single bools** (`GEvolutionaryAlgorithmPostOptimizer`): it flipped every bool of
  every child, so that it reached only its start values and their complement. Its integers and bools have the
  automatic probability now, and its least step width is the automatic one, 1e-6 instead of 0.001 of the range.
- **`ea` and `acor` come closer to an optimum by default** (behaviour change): the automatic `min_sigma` of
  `gauss()` and `int32Gauss()` (`OA::DEFAULT_MIN_SIGMA`) is 1e-6 of the range instead of 0.001, and the least
  width with which `acor` samples 1e-8 instead of 1e-4. The adaption file of `GLineFitIndividual` leaves
  `min_sigma` automatic. *Migration:* `.min_sigma = 0.001` (`"min_sigma": { "value": 0.001 }`) gives the
  former limit of `ea`.
- **The difference quotients of `cgd` use a larger step by default** (`finite_step`; behaviour change): 0.01 per
  mill of the range instead of 0.001. With the smaller one an objective given with six digits, as an external
  program prints it, left a descent near its start from about 10 parameters on. *Migration*: a smooth function
  computed in full double precision comes closer to its minimum with `finite_step` 0.001.
- **The termination file ends the whole run** (`termination_file`; behaviour change): it ended the algorithm that
  had it, and the next one of the chain started. The run now ends in order with the best so far, as after a stop
  request (`HaltAction::END_RUN`). *Migration*: to go on with the next algorithm, register a halt criterion of
  your own with the action `END_ALGORITHM`.
- **The configuration file of each algorithm says which stall limit suits it.** The comment of
  `max_stall_iterations` ends with advice for the algorithm, in every file that is written anew; the defaults
  are the same. A settings struct adds such text to a setting of its base with `Gem::Common::addToComment()`.
- **OA state removed from the individual.** The per-individual best-known-fitness and
  stall counters are gone (that bookkeeping lives only on the algorithm). The
  adaption-retry limits `max_unsuccessful_adaptions` / `max_retries_until_valid` **moved
  onto the OA-owned adaption configuration** — the individual's config file no longer
  accepts those keys; set them on the adaption config instead.
- **Each retry of an adaption that violates a constraint starts from the parent's values.** It went on
  from the refused values, so the steps of up to eleven attempts added up and a child could lie much
  further from its parent than the step widths say. Problems whose optimum lies on a constraint gain
  most, above all with a narrow feasible region.
- **An integer that a step beyond a bound leaves as it was does not count as adapted.** The adaption
  tries again, where such a child used to be evaluated although it equalled its parent.
- **Population-uniform rules are shared.** Optimization direction, evaluation policy,
  sigmoid parameters and the constraint object were hoisted out of every individual into
  a single reference-counted `GProblemPolicy`, so they travel/checkpoint once per
  population.
- **Candidates hold no random-number engine.** The per-individual RNG (`gr_` /
  `getRandomEngine()`) was removed; a candidate is pure data. Code that drew randomness
  inside `evaluate()` via `getRandomEngine()` should now lease a proxy:
  `auto l = Gem::Hap::randomProxyPool().acquire(); /* draw from *l */;`.
- **Large problem constants** (a training set, a target image) live in the individual
  module's load-once store (`GProblemStoreT`, filled from the factory's `init_()` hook),
  not on each individual.
- **Individuals given with `GOptimizer::push_back()` are seeds** (a behaviour change): they stand
  first and unchanged in the start population, and the content creator (`registerContentCreator()`
  or `--individual`) fills the rest of it. Before, a pushed individual silenced the content creator
  and the algorithm filled its population with random copies of the pushed one. Without a content
  creator the algorithm still fills from the given individuals. The problem is given to GOptimizer
  only: an algorithm object that carries individuals is refused by `addAlgorithm()` and
  `registerDefaultAlgorithm()` (they were moved into GOptimizer silently), and the content creator
  of the algorithm factory (`GOAFactoryT::registerContentCreator()` and the factories' constructors
  with a content creator) is removed.
- **`setParameterValues<std::int32_t>()` refuses a value outside the bounds of its parameter** (a
  behaviour change), as the floating-point channels did; both bounds of an integer are values it may
  take. Before, the value was stored and folded into the range when read.
- **The swarm refuses a genome without floating-point parameters**, as the other algorithms that move
  floating-point parameters only do; integer and boolean parameters beside them are noted in the log
  and left unchanged.
- **Faster hot loops:** the sep-CMA evolution strategy, PSO 2011, simulated annealing and the ant
  colony draw their normal deviates through hap's `GNormalDistributionT`, the Pareto ranking reads the
  fitness values once and tests each pair of individuals once, and an archive replaced in every
  iteration reuses its entries; results and settings are unchanged.

## 3. Normalized coordinates and dimensionless mutation

- A floating-point parameter is stored in a **normalized internal coordinate**; the
  user-visible value is its affine image. This is invisible above the genome
  read/write layer — `evaluate()` and inspection always see external (user) values.
- A parameter is **bounded** (`Genome::Bounds{lo, hi}`) or **unbounded**
  (`Genome::Unbounded{.init_range = {lo, hi}}`). A bounded value folds
  into `[lo, hi)` on every write; an out-of-range **external assignment throws**.
- **The best value possible is an evaluation error, as NaN is** (behaviour change): `-infinity` and the
  lowest double when minimizing, `+infinity` and the largest double when maximizing, for every criterion.
  No other candidate could replace such a result, and it is mostly a mistake (the logarithm of 0, an error
  code with the wrong sign). The worst side stays a result; `worstCase()` gives it.
- **A value that a program writes into a genome is a finite number**: NaN or an infinity is refused by
  `init()` (when the genome is set), `initRange()`, `setParameterValues()` and `setFpParameterValues()`, also for a
  parameter without bounds.
- **`setFpParameterValues()` takes every value of a range**: a double just below the upper bound of a float
  parameter became the bound as a float and was refused; it is written as the float below the bound.
- **A start value that the genome cannot hold is warned about**, once per genome structure: a small value
  in a wide range, such as a float 0.01 in `[0, 1e6)`, reads back changed by more than 0.1 %, as the
  genome holds the position in the range (`docs/writing-optimization-problems.md`: make the logarithm
  the parameter).
- **Mutation parameters are dimensionless fractions of a parameter's range** (σ, σ
  bounds, the GD/CGD step, the PSO velocity fraction): `1.0` = the full range. The same
  default works for any range. Rates/probabilities (`sigma_sigma`, `adaption_probability`, …) are
  unchanged.
- **The EA recombines σ per Gauss group.** With `recombine_sigma` (the default) and several
  parents, a child's σ in each Gauss group is the mean of the parents' σ in that group,
  clamped to the group's band. Before, the first group's mean was written into every group,
  so a genome with groups of different bands (example cuda-worker) lost its per-group σ.
- **Example cuda-worker's start radius works** (key `start_radius`). A value >= 0 is the radius every triangle starts
  with; the random initialization drew every radius anew, so the key had no effect. Its
  default is now -1, a random radius in `[min_radius, max_radius)`, which is what the example
  did before.
- **Example cuda-worker builds in float only.** The option `GIMAGE_USE_FLOAT` and the double
  kernel are gone: a consumer GPU runs FP64 at a fraction of its FP32 rate, and an 8-bit image
  needs no more than float. Its CUDA backend reads `config/GCUDABackend.json`.
- **Example cuda-worker's `n_triangles` is at most 500** (it was 1000), so that the kernel holds
  the triangles of an individual in the shared memory of a block with every fitness measure. A
  configuration with 501 to 1000 triangles is refused when it is loaded.

## 4. Configuration files

- **Configuration files are now strict, standard JSON** (previously Boost.PropertyTree /
  XML). Boost.PropertyTree has been removed from Geneva entirely; the individual→tree
  dump moved to JSON as well. Configs use native JSON scalars (numbers, booleans).
- **A number in quotes is refused.** A number or a boolean is written without quotes,
  `"value": 5`; the reader no longer takes `"value": "5"`, the all-strings form of older files,
  as the number 5, but refuses it with a message that names the key and what is expected. A text
  or a path is in turn written in quotes: a version `1.10` without them was read as "1.1E0".
- **Enumerations are written and read by name**: `"sorting_mode": "MU_COMMA_NU_SINGLE"`,
  `"cp_serialization_mode": "JSON"`, `"max_mode": "MINIMIZE"`, and so for every enumeration key
  (`parent_choice`, `step_control`, `direction_rule`, the error estimation's `mode`, `update_rule`,
  `eval_policy`, `parameter_type`, `demo_function`, `transfer_function`, `target_function`,
  `meta_optimization_target`). The number of a value, without quotes,
  is still read, so files of earlier runs work and `--update_configs` rewrites them with names; a
  number in quotes is no name and is refused. A wrong name is refused with the list of names and
  the nearest one. The comments of these keys name the values. `step_control` and `direction_rule`
  were read as plain integers and cast unchecked, so that a value outside
  the enumeration ran with a mode that does not exist; it is refused now. An enumeration option on
  the command line (`--sorting_scheme`, `--serialization_mode`, ...) takes a name or a number as
  well, its help shows the default by name and lists the names. A program's own enumeration in a
  configuration file or on the command line needs a name table (`gem_enum_names()`, see
  `common/GCommonEnums.hpp`); without one it does not compile. Removed for it:
  `Gem::Common::serializationModeChoices()` (the generic `enumNameList<E>()` gives the names) and
  `Gem::Courtier::GPU::backendKindFromString()` (`GGPUConsumerConfig::backend` is a `BackendKind`).
- **An unknown key ends the program.** A key of a configuration file that no parameter reads --
  at the top level or inside a group such as `"population"` -- is an error that names the
  nearest known key (`Did you mean "max_stall_iterations"?`), since a misspelled key left its
  default in force with only a warning among the start-up notes. A program started with
  `--ignore_unknown_keys` (or `GParserBuilder::setUnknownKeyIsError(false)` in code) warns and
  ignores the key; `--update_configs` drops stale keys as before and names each, those of a group
  included. The value of a key that has a new name is not dropped but moved to that name (the log
  says so; the new key counts where a file holds both). A configuration file that is a symbolic link
  stays one, and an updated file keeps its permissions.
- **A key that stands twice in one object of a configuration file is refused**, naming the key and
  the line; the last one used to win without a word. This holds for every file read with
  `Gem::Common::parseJsonFile()`.
- **A default that a configuration file cannot hold is refused where the parameter is registered**:
  an infinite or NaN `double` (a limit that may be absent is a `std::optional`), an empty text of a
  `std::optional`; a `char` does not compile. The program used to refuse the file it had just written.
- **A key that a file leaves out takes its default at every read**, also when the same
  `GParserBuilder` read another file before; and the call-back of a parameter may read another
  configuration file, which hung.
- **A time is written as hh:mm:ss, mm:ss or seconds wherever it is configured** (a `GHmsDuration`;
  "600", "10:00" and "00:10:00" are the same): the consumers' ping interval, first-contact limit and
  reconnect limit (members `pingInterval`, `clientFirstContactLimit`, `clientReconnectLimit` are
  `Gem::Common::GHmsDuration`), `--client_wait_limit` and `--max_client_duration` of the launcher, the
  external evaluator's `evaluation_time_limit` and the `inter_measurement_delay` of GDelayIndividual
  and the sub-client benchmark. A plain number of seconds is read as before; `--help` shows the
  defaults as hh:mm:ss. The seconds take a fraction to the millisecond ("0.3", "10:00.5",
  "00:00:00.300"; `GHmsDuration::value` is `std::chrono::milliseconds`). (The networked consumers'
  `reclaim_lease_ms` and `give_up_window_ms` are gone, see section 5: the time limits are the
  algorithm's submission policy.)
- **A probability is called one** (a breaking change for configuration files): `amalgamation_likelihood`
  (EA) is `amalgamation_probability`, GDelayIndividual's `throw_likelihood` is `throw_probability`
  (the members follow).
  `n_producer_threads` of `GOptimizer.json` is `n_random_number_threads` ("producer" is courtier's
  role of Geneva); the examples' option of that name follows.
- **A key stands only where it acts, and its comment says first what 0 means.**
  `stall_counter_threshold` (reset the adaption state of all parents but the best after that many
  iterations without improvement; 0: never) is a key of the EA only (`GParentChildSettings`); the
  files of the other algorithms, which never acted on it, no longer hold it. Every key whose 0 has a
  meaning says so at the start of its comment (`0: none`, `0: no limit`, `-1: at every improvement,
  0: never`, ...). A configuration file spells an enumerator exactly as its C++ name: the benchmark
  `GCUDAOptBenchmark` no longer reads `benchmark_function` in any case.
- **A `GFunctionIndividual` with a function number it does not know fails its evaluation**, on the CPU and
  in the kernel of the example function-gpu; it had the result 0, which looks like a perfect one.
- **An option and the key of the same setting have one name** (a breaking change for
  configuration files and command lines): in `GOptimizer.json`, `individual_module_path` is
  `individual` (`--individual`, `-i`), `module_paths` is `modules` (`--module`, `-m`, repeatable) and
  `algorithms` is `optimization_algorithms` (`--optimization_algorithms`, `-a`); `--cp_file` is
  `--checkpoint` (`-f`), and the new key `checkpoint` (null: none) names the checkpoint to resume from
  in the file, the option winning over it. An old key or option is refused, naming the nearest
  known one.
- **The checkpoint keys of an algorithm form one group** (a breaking change for configuration files):
  `"checkpoint": {"interval", "directory", "base_name", "overwrite", "format"}` replaces `cp_interval`,
  `checkpoint_location.cp_directory`, `checkpoint_location.cp_base_name`, `cp_overwrite` and
  `cp_serialization_mode`; the members of the settings struct are `checkpoint_interval`,
  `checkpoint_directory`, `checkpoint_base_name`, `checkpoint_overwrite` and `checkpoint_format`. The
  parameter scan's `size` is `"population": {"size"}`, as for the EA. `settingGroup(label,
  entries...)` holds one or more entries under a group key and replaces `settingPair()`; the parser's
  `registerFileGroup()` and `resetFileGroupDefaults()` replace its two-parameter registration. An old
  key is refused, naming the nearest known one.
- **A settings struct states each key once** (`common/GSettings.hpp`; a breaking change for problem
  authors): a struct's `static auto keys()` returns its entries (`setting(key, &S::member,
  comment)`, `settingGroup()` for members under one group key), and `registerFileSettings()`,
  `registerCLSettings()` (with a prefix per instance), `mergeGivenSettings()`, `readSettings()` and
  `writeSettings()` follow from it; its optional `check()` refuses values that do not fit and never
  corrects them. An individual's `Config::keys()` replaces `describeConfig()`, and
  `readSettings<X::Config>(path)` the `readConfig()` of GFunctionIndividual and GDelayIndividual; every
  courtier configuration struct describes its keys, and the consumers' durations are
  `std::chrono::seconds`. The parser reads `std::chrono` durations (the count of their unit, as before),
  `GHmsDuration` ("hh:mm:ss"), vectors and arrays on the command line, and options written only when
  given (`std::optional`). Keys, values and help texts are unchanged. A GDelayIndividual
  `throw_likelihood` outside [0, 1] is refused rather than clamped. The example
  `libs/common/examples/settings` shows the whole of it.
- **Every optimization algorithm has a settings struct, and it is the API** (a breaking change):
  `GOptimizationAlgorithmSettings` (the keys every algorithm has), `GParentChildSettings` derived from
  it, and one struct per algorithm derived from one of the two (`GEvolutionaryAlgorithmSettings`,
  ..., the meta-EA has the EA's). `alg.settings().max_iterations = 100;` sets a value,
  `alg.settings() = s;` takes a whole struct and `alg.checkSettings()` checks it at once (one way, as
  for an individual: there is no `setSettings()`); the single setters and getters of
  configured values are gone (`setMaxIteration()`, `setPopulationSizes()`, `setCheckpointBaseName()`,
  `setMaxTime()`, the parameter scan's `setParameterSpecs()` and `setNSimpleScans()` -- a simple
  scan is `parameter_options: "s(N)"` --, ...). A member is named after its former member, the key
  is unchanged (`max_duration` is a `Gem::Common::GHmsDuration`, `cp_directory` a `std::filesystem::path`). A struct's
  `check()` refuses what does not fit and corrects nothing: a cooling timescale below 1, an L-BFGS
  memory of 0, no swarm neighborhood, fewer than two neighborhood members, which the setters raised,
  are refused now. It runs after the factory read the file and at the start of every run. A
  default-constructed algorithm has the defaults of its configuration file (an EA now has 42
  individuals with 2 parents, not 100 with 1). A negative number for an unsigned option of a
  command line is refused.
  The constructors that took a value are gone as well (`GAntColonyOptimization(archive_size)`,
  `GStandardPSO2011(swarm_size)`, `GSwarmAlgorithm(n_neighborhoods, n_members)`,
  `GGeneralizedSimulatedAnnealing(n_chains)`, `GNelderMead(n_simplices)`,
  `GConjugateGradientDescent(n_starting_points, ...)`): construct the algorithm
  with its default constructor and set the member (`alg.settings().archive_size = 20;`) or a whole
  struct (`alg.settings() = s;`). A size they replaced silently when it was too small (an archive or
  swarm below 2, no chain, no neighborhood, fewer than two members) is refused by `check()`.
- **An individual's own settings are a struct too** (a breaking change): `GGenomeSettings`
  (`eval_policy`, `sigmoid_scale`, `barrier`, `max_mode`, keys and members alike) lives in the problem policy
  an individual shares with its clones, so a change through one reaches them all; `ind.settings().max_mode =
  MaxMode::MAXIMIZE;` sets a value (one way: there is no `setSettings()`), `ind.checkSettings()` checks the
  values at once, the start of a run checks them anyway.
  `setMaxMode()`/`getMaxMode()`, `setEvaluationPolicy()`, `setSteepness()`, `setBarrier()` and their
  getters are gone. `check()` refuses a scale or barrier that is not positive, after the factory
  read the file and at the start of every run.
  The meta-optimizer individual's own keys are `GMetaOptimizerSettings` (`metaSettings()`,
  `setMetaSettings()`, which also sets the number of results the target needs; members
  `tuning_file`, `n_runs_per_candidate`, `final_rating_factor`, `fitness_target`, `mo_target`, `sub_ea_config`,
  `sub_adaption_config`, `sub_individual_config`); its setters and getters are gone.
- **The external-evaluation protocol was rewritten** (a breaking change for external
  evaluators; the bundled `evaluator.py` was rewritten to match). The exchange files of an
  evaluation live in a run directory of its own (next entry on the external evaluator) instead of
  files named by the individual's address, so clients that share a working directory no longer
  write to the same files. A variable of the setup document has the type `"double"`, as in the
  parameter document; the old word `"GConstrainedDoubleObject"` is refused with that hint.
- A generated **configuration reference** lives in `docs/config-reference/`. Programs can
  materialize/refresh their config files with `--update_configs` (programs without Geneva's
  launcher honor it too: `Gem::Common::finishConfigEmission()` logs the end of the pass and the
  program's `main()` returns after it; a GOptimizer program ends inside `optimize()`).
- **A run can end after a number of evaluations: `max_evaluations`** (every algorithm's
  configuration file, `settings().max_evaluations`; 0, the default, means no limit). A run uses at most this many
  evaluations, often fewer, because an iteration is never cut: before it
  starts, the algorithm states the evaluations it will request (exactly, or an upper bound for
  gradient descent's line searches and Nelder-Mead), and the run ends instead if they would exceed the limit --
  with 2 parents, 20 children and a limit of 123 after 6 iterations and 122 evaluations. The
  count (`nEvaluations()`) holds every individual that is evaluated (an unchanged one is not),
  whatever the consumer; a consumer's resubmission of one is not counted again. It is kept in
  the checkpoint, and the limit is that of the resuming job. A limit that leaves no room for the
  first iteration, a limit together with the MINOS mode of the error estimation, and a limit on an
  algorithm of one's own that does not state its count (`nextIterationEvaluations_()`) are
  refused at the start. In a chain each algorithm has its own limit.
- **A parameter entry of the wrong form is refused.** Each parameter is an object with a
  `"value"` -- a list for a vector or array parameter -- as in
  `"cp_overwrite": { "value": false }`; a combined parameter is an object of such entries. A
  known key in another form (the flat `"cp_overwrite": false`, an object without `"value"`, a
  list where one value belongs) was skipped without a word, leaving the default in force; it is
  now an error that names the key and the form it needs. An absent key keeps its default.
  An array parameter refuses a list of another length than its own; a longer list lost its
  surplus, and the missing values of a shorter one kept their defaults. A registration whose
  key in the file is taken is refused as well: two combined parameters with one group label, a
  parameter named like a label or `header`, or a combined parameter with two equal names wrote
  the same entry, and the later one replaced the earlier one.
  So is a value that does not read as its parameter's type: a boolean other than `true`,
  `false`, `1` or `0` (it read as `false`), a number with text or a remainder (`2.5` for an
  integer read as 2), a negative number for an unsigned key (`-1` wrapped around to
  4294967295), and for an enumeration a name or a number that is none of its values (a text for
  `max_mode` read as 0, i.e. minimize). The error names what the value must be.
- **The environment variable `GEM_CONFIG_BASE_DIR`** names a directory below which a
  program's configuration files are placed (a relative path is resolved against it, the
  directory is created). `GParserBuilder::writeConfigFile()` follows it too; it wrote to the path
  as given, so the file a program wrote was not the one it then read.
- **`GParserBuilder::parseConfigFile()` and `updateConfigFile()` throw** a `gem_exception`
  that names the file and the cause when the file cannot be read or applied, and return
  `void`. They used to log the error and return `false`, which most callers ignored -- a direct
  `readConfigFile()` of an optimization algorithm among them -- so a configuration that could not be
  applied ran on its defaults. Code that tested the result drops the test.
- **`GParserBuilder::parseCommandLine()` throws `Gem::Common::GCommandLineError`** for a
  malformed command line (an unknown option, a value that does not read as its type, a missing
  value, a word that belongs to no option). It used to print the error and the usage and end the
  process, and to skip such a word: `--client false` ran as a client, `pop=500` kept the default,
  `--start 1 2 3` read one value. A flag takes no value (leave it out for "no"), and an option that
  takes several values is repeated for each. The exception carries the
  help text (`usage()`); a program that does not catch it ends through the fatal report with the
  message and the exit code 1.
- **`-a` names the whole chain of a run, with named files per entry** (a behaviour change):
  `-a "ea(adaption=/some/dir/mut.json, settings=/some/dir1/ea1.json),nm,ea(settings=/some/dir2/ea2.json),cgd"`.
  Each entry is a mnemonic, optionally followed by files in parentheses, each as `name=path`, which
  are read and must exist; only the algorithm's factory knows the names it takes
  (`GOAFactoryT::fileNames()`: `settings` for every algorithm, `adaption` for the adapting ones,
  the adaption file `GAdaptionRules` reads) and refuses others, a name given twice and a file
  without its name (the positional form `ea(./ea1.json)`). Without `settings=` the algorithm's
  standard file applies, without `adaption=` the default derived from the genome. Each entry is
  added as `GOptimizer::addAlgorithm(mnemonic, files)` adds it, so two
  entries of one mnemonic with different files are two algorithms with different settings. Given,
  `-a` replaces every algorithm the program set in code -- by mnemonic or as an object
  (`addAlgorithm()`, `registerDefaultAlgorithm()`) -- and a log line names what it replaced;
  before, `-a` was appended to the algorithms of `addAlgorithm()` and replaced the others. The value is quoted in the shell; a path that contains a
  comma or a parenthesis cannot be given with `-a` (`addAlgorithm(mnemonic, files)` takes
  it in code). A malformed entry, an unknown mnemonic or a missing file ends the program at the
  start with a message that names the entry. `GOptimizationDescription::algorithms()` returns
  `GAlgorithmEntry`s (mnemonic, files by name); `parseAlgorithmList()` reads a value of `-a`.
- **"Not set" is `null` in a file, `std::optional` in code and the option left out on the command
  line** (a behaviour change). The word `"empty"` was the value of a string that was not set
  (`--cp_file`, `termination_file`, `custom_options` of the external evaluator, the monitor options
  of the examples), beside `""` for others (`individual_module_path`); a file called `empty` could
  not be named. Such a setting is a `std::optional` now, and `GSettings` / `GParserBuilder` read and
  write a `std::optional` member in a file as JSON `null` when it is not set (before, a
  `std::optional` member was an option of the command line only). An empty string is refused in a
  file and on the command line, with a message that names the key or the option; the help shows no
  default for such an option. What a program meets: `GOptimizationDescription::checkpointFile()`
  returns a `std::optional<std::filesystem::path>`; `GOptimizationAlgorithmSettings::termination_file` is a
  `std::optional<std::filesystem::path>` that acts whenever it is set; the
  constants `DEFAULTTERMINATIONFILE`, `GEEI_DEF_CUSTOMOPTIONS` and `GEEI_DEF_RUNID` are gone; the
  keys `individual_module_path` and `algorithms` are `null` when not set. A file written before holds `""`
  or `"empty"` for these keys: `""` is refused, `"empty"` would now name a file of that name;
  either is replaced by `null` (or the file is written anew).
  `GParserBuilder::registerCLParameter()` for a `std::optional` takes a value for the option given
  without one. Where a function took the word `"empty"` for "none" (the caller of the range
  checks of `common`, the plot name of `GDataLog::plot()`, a comment), the empty string says it.
- **The chain of a run can be kept in `GOptimizer.json`** under the key `algorithms`, written as the
  value of `-a` (`"algorithms": {"value": "ea(settings=./ea1.json),nm,cgd"}`), so that an installed program
  such as `geneva-optimize` is configured by its files alone. `null` (the default) names no chain.
  The precedence is `-a`, then the key, then the chain set in code, then the default algorithm;
  the key is checked as `-a` is, and its messages name the key. A chain from the key replaces the
  one set in code as `-a` does, and the log line names where it came from.
  `GOptimizationDescription::algorithms()` returns the chain of `-a`, else the key's;
  `algorithmsSource()` says which.
- **The command line carries what differs from one start of a program to the next** (a breaking
  change): the role (`--client`), the consumer and its connection options, the client limits,
  `--record_dir`, the modules, the individual, the checkpoint (`--cp_file`), `--update_configs`, the
  help, and the chain (`-a`). The 40 limit options of the algorithms are removed,
  `--<mnemonic>MaxIterations`, `--<mnemonic>MaxStallIterations`, `--<mnemonic>MaxSeconds` and
  `--<mnemonic>MaxEvaluations` for every mnemonic (`--eaMaxIterations`, ...): the same limits are the
  keys `max_iterations`, `max_stall_iterations`, `max_duration` ("hh:mm:ss") and `max_evaluations` of
  each algorithm's file -- the standard one, or one named with `-a "ea(file)"`. `--parameterSpec` is
  removed too: the scan's parameters are the key `parameter_options` of the parameter scan's file.
  In code they are `settings()` members. With them go `GOACommandLineSettings` and
  `GOAFactoryT::commandLineSettings()`, `GParameterScanFactory` (its `setCLParameterSpecs()`,
  `getCLParameterSpecs()`, `resetCLParameterSpecs()`; the scan's factory is the scaffold
  `GOptimizationAlgorithmFactoryT<GParameterScan>`) and the hook that registered an algorithm's
  options, `GProviderT::addCLOptions()`.
- **The parameter scan's default scans every parameter within its bounds:** `parameter_options` is
  empty by default (was `"d(0, -10., 10., 100), d(1, -10., 10., 100)"`, the first two doubles from
  -10 to 10 whatever their bounds); empty scans every active parameter within its declared bounds
  (without bounds: its initialization range): in the modes that draw their points (`scan_mode`
  `RANDOM`, the default, and `AROUND_START`) 10000 points (`DEFAULT_PAR_SCAN_POINTS`), each drawing
  every parameter, on a `GRID` the full grid, whatever its size -- 100 points per floating-point
  parameter, every integer value, both booleans. An own specification is used as before.
  A grid takes no memory: its values are computed from the position (`evenlySpacedAt()`), and
  `ScanAxis::grid` is gone, also from a checkpoint; the full range of an int32 took 16 GiB. Under
  `max_evaluations` a scan with more points than 64 bits can count runs as well.
- **The parameter scan's `scan_mode` replaces `scan_randomly`** (`ScanMode`; in a file `RANDOM`,
  `GRID` or `AROUND_START`): `AROUND_START` scatters the points around the start individual -- the
  first one given, the best of those a chain hands over -- a numeric parameter normally distributed
  with the standard deviation `scan_sigma` (0.05 of its range; with `scan_sigma_absolute` in its own
  units, for bounds that are only nominal; integers at least 0.5, rounded), reflected at the ends of
  its range, a boolean one flipped with `scan_flip_probability` (0.1). A parameter without bounds
  takes its standard deviation from its initialization range and is not reflected.
- **A parameter-scan specification is read into plain values:** `Genome::parseScanSpecs(text)`
  returns `ScanSpecs`, a vector of `ScanSpec<T>` (index, boundaries, steps) per type and the item
  count of a simple scan (`simple_scan_items`); `GParameterPropertyParser`, `GParPropSpecT` and
  `SimpleScanSpec` are gone. The scan holds one `ScanAxis<T>` per scanned parameter in place of
  `GScanParInterface`, `GBaseScanParT`, `GScanParT`, the leaves `GBScanPar`, `GInt32ScanPar`,
  `GDScanPar`, `GFScanPar` and `fillWithData()`. The grammar, the key `parameter_options` and the
  messages stay; a checkpoint of a scan written before does not load. `GProgressPlotMonitorT::getLabel()`
  takes a `ScanSpec<fp_type>`. *Migration*: `parseScanSpecs(text).d` for `iterators<double>()`,
  `simple_scan_items.value_or(0)` for `nSimpleScanItems()`.
- **The parameter scan refuses a range beyond the bounds of its parameter** when the run starts (and
  a specification naming a parameter the individual does not have): such points were evaluated
  elsewhere than asked, a double clamped to its bound (several points at one value), an integer folded
  back into its range. A floating-point range may still end on the upper bound.
- **A quality threshold and a termination file act when they are set** (no switch beside them):
  `quality_threshold` is a `std::optional<double>` (`null` in a file: no threshold) and
  `termination_file` a `std::optional<std::filesystem::path>`; the keys stand directly in an algorithm's file.
  `has_quality_threshold`, `terminate_on_file_modification`, the groups `quality_termination` and
  `touched_termination` and the constant `DEFAULTQUALITYTHRESHOLD` are gone; a file that still names
  them is refused.
- **Ant colony optimization constructs 10 ants per iteration by default** (`n_ants`, was 2): with the
  shared stall limit of 20 iterations, 2 ants stopped 115 of 300 runs on a 2-D bowl early, far from its
  minimum; 10 ants met the tolerance in 300 of 300.
- **A Geneva program ends on an error nobody handles with a message and the exit code 1**, not
  with an abort and a core dump: the constructor of Geneva's description
  (`GOptimizationDescription`, built by `runOptimization()`) makes
  `Gem::Common::installFatalReport()` (`common/GFatalReport.hpp`) the terminate handler of the
  process; a program without it calls it in the first line of `main()`. Nothing is unwound on the
  way, so under MPI no process finalizes MPI while others wait for it, and `mpirun` ends the whole
  job. A program that wants its own terminate handler sets it after constructing the description. A `std::terminate()` with no exception in
  flight, an internal fault, still aborts, for the core dump.
- **Processes that start together in one directory without configuration files no longer
  race on creating them** (the ranks of an MPI job, clients started by one script): a missing
  file is written to a temporary name and renamed into place, so no process reads a part of it,
  and a process that finds the file created in the meantime goes on instead of failing with
  "You have specified an existing file". `Gem::Common::writeJsonFile()` and
  `GParserBuilder::writeConfigFile()` write the same way: a failed write (a full disk) is a
  `gem_exception` and leaves the old file, and a symbolic link at the target is replaced by a file.

## 5. Parallelization and consumers

- **A program's `main()`: Geneva on courtier's launcher.** The start of a program -- the command
  line, the modules, the choice of consumer, the role of the process, a client's run -- moved
  from the driver (`Go2`, now `GOptimizer`, see section 7) to courtier's launcher
  `Gem::Courtier::GLauncherT<GGenome>` (`courtier/GLauncherT.hpp`); `GOptimizer` is the
  optimization driver only. What 1.11 and the development snapshots wrote as
  ```cpp
  Go2 go(argc, argv, "./config/Go2.json", user_options);
  if(go.clientMode()) { return go.clientRun(); }
  /* ... */ go.optimize();
  ```
  is now, in the short form,
  ```cpp
  return Gem::Geneva::runOptimization(argc, argv, {
      .user_options = [&](Gem::Common::GParserBuilder &gpb) { Gem::Common::registerCLSettings(gpb, options); },
      .optimize = [&](GOptimizer &go) { /* ... */ go.optimize(); return 0; }});
  ```
  and, in the long form for a program that sets something on the launcher (a consumer chosen in
  code with `setConsumer()`, which `--consumer` on the command line overrides, also a consumer the
  program builds itself, `addModulePath()`, `registerItemProcessor()` for a client), Geneva's
  description and the launcher are built in `main()`:
  `GOptimizationDescription geneva; GLauncherT<GGenome> launcher(argc, argv, "./config/GOptimizer.json");
  return launcher.run(geneva, {.produce = [&] { GOptimizer go(geneva); /* ... */ return 0; }});`
  (the examples simple-optimizer and paraboloid-2d show the two forms, external-evaluator a choice
  made on the launcher). The optimization (`optimize`, in the long form `produce`) runs on the submitter only; `prepare(role)` runs in
  every process (constant problem data, an exit before anything runs). `run()` returns: `--help`
  gives 0, a malformed command line prints the error and the help text and gives 1. With
  `--wait_for_clients N` the submitter waits before producing until its consumer reports N connected
  clients, and ends with an error after `--client_wait_limit` seconds (600) with fewer, or at once
  where an MPI job has fewer client ranks than that. Removed from
  the driver: the constructor `Go2(argc, argv, config_file, options)`, `clientMode()`,
  `clientRun()`, `setClientMode()`,
  `registerConsumer()`, `consumer()`, `setConsumerName()`, `getConsumerName()`, `addModulePath()`,
  `setModulePaths()`, `getModulePaths()`, `setMaxClientTime()`, `getMaxClientTime()`,
  `updateConfigsMode()` (ask `Gem::Common::GParserBuilder::updateInPlace()`), `helpRequested()`
  (the launcher's `helpRequested()`), `parseCommandLine()`, `parseConfigFile()`,
  `addConfigurationOptions()` and `getNProducerThreads()`; `GOptimizer()` and
  `GOptimizer(const GOptimizationDescription &)` remain. The keys of `GOptimizer.json` are unchanged
  (`consumer` and `module_paths` are the launcher's, the others Geneva's). A program's own options register into
  the launcher's `GParserBuilder` (`user_options`), not into a `boost::program_options` group.
- **One consumer per process.** A process uses a single consumer held in a process-global
  `GConsumerRegistry`; an algorithm submits to it and gets back a fully-evaluated
  population, transport-agnostic. The former per-algorithm broker/executor injection —
  `setBroker` / `setLocalConsumer` and the `GBrokerT` / `GExecutorT` wrappers — has been
  **removed**. Serial execution is just the local thread consumer (`threads`) with one worker.
- **Only changed work items are evaluated:** a consumer processes the due items of a submission (a
  new one, or one marked due -- every change of an individual marks it) and leaves processed ones
  untouched; GSA, Nelder-Mead and gradient descent no longer evaluate their unchanged points again
  (gradient descent keeps the evaluated difference quotients of a starting point that did not move).
  An evaluated seed is kept as it is; one marked processed with raw results only
  (`markAsProcessedWith()`) is refused when the run starts.
- **Meta-optimization** (tuning an algorithm's own parameters) is now the single facility
  `GMetaEvolutionaryAlgorithm` (example meta-optimizer), which evaluates its umbrella individuals on
  its own orchestration pool while their sub-optimizations submit to the one process
  consumer — so the consumer is never re-entered.
  The default search range of the number of parents is 1 to 5 (was 6), so that every point of
  the default search space fits a comma selection (at least 5 children); a sub-run with 6 parents
  and 5 children was refused.
- **Every consumer is a module of its own**, built for `GGenome` like a module of a third party
  (one line on courtier's provider: `consumerManifest<GStdThreadConsumerProviderT<GGenome>>()`) and
  installed next to `libgemfony-geneva` as `libgemfony-geneva-<consumer>.so` (`threads`, `websocket`,
  `mqtt`, `mpi`, `batch`, as built); the launcher loads the chosen one (`Gem::Geneva::consumerModules()`
  says where they lie), `threads` when none is named. Geneva's own consumer catalogue
  (`geneva/GConsumerSetup.hpp`, `geneva/GConsumerPlugin.hpp`) is removed. `libgemfony-geneva-mpi`
  carries the `mpi` consumer. The process's one MPI environment lives in courtier's MPI library
  `libgemfony-courtier-mpi`, which the module links:
  `Gem::Courtier::mpiEnvironment()`, `mpiEnvironmentOn()` and `mpiProcessRole()` in
  `courtier/mpi/GMPIEnvironmentAccess.hpp`, next to the environment class
  (`courtier/mpi/GMPIEnvironment.hpp`, formerly under `courtier/transport/`). No other Geneva
  library links MPI, so Geneva programs start on machines without an MPI library; asked for
  `--consumer mpi` where the module cannot be loaded, the launcher names the module and the
  reason. No program links the module: it is a module library, not an exported
  target (`Geneva::geneva-mpi` is gone). A program that names the environment's functions links
  `gemfony-courtier-mpi` (`Geneva::courtier-mpi`, which carries MPI; `find_package(Geneva)`
  finds MPI for it).
- **Parallelism inside one evaluation: `GMPISubClientOptimizer` and `GMPISubClientIndividual`
  are removed; their replacement is courtier's MPI cascade**, `Gem::Courtier::GMPICascade`
  (`courtier/mpi/GMPICascade.hpp`, in `libgemfony-courtier-mpi`, `Geneva::courtier-mpi`). It
  splits the job into the submitter and groups of a lead and its members, as before with
  1 + clients x group size processes. Porting: the sub-client job given to
  `registerSubClientJob()` becomes a `GMPIGroupMemberI` that `cascade.serve()` runs on every
  member; an individual that used `getCommunicator()` in `evaluate()` becomes MPI-free, and the
  lead's item processor (`registerItemProcessor()` of the launcher, which hands it to the lead's
  client) evaluates it in a round,
  `cascade.round()`; `sub_client_group_size` is the same key in `config/GMPICascade.json`
  (`GMPICascadeConfig::load()`). Example mpi-subclients shows it. `courtier/GMPIHelperFunctions.hpp`
  (`mpiScatterWhile()`, `mpiGatherWhile()`, `MPICompletionStatus`, ...) is removed with them; its
  replacement is `courtier/mpi/GMPIPolledCalls.hpp` (`mpiScatter()`, `mpiGather()`,
  `waitPolled()`, `probePolled()`; `checkMPI()` throws if an MPI call failed).
  A member's `setUp()` runs at the first command of its lead, `lead()` or the first round, no
  longer when it enters `serve()`: a lead that ended before, for example because `requireRole()`
  refused its role, left members with a collective `setUp()` waiting for ever, and the reason was
  never printed. Then neither `setUp()` nor `tearDown()` is called now.
- **A program that builds its consumer without the launcher passes the configuration struct of
  the consumer's family** to courtier's functions, with the location of the consumer modules:
  `Gem::Courtier::buildConsumer<GGenome>(GStdThreadConsumerConfig{.nThreads = 1},
  Gem::Geneva::consumerModules())`, `buildConsumerClient<GGenome>(GWebsocketConsumerConfig{.ip =
  "server", .port = 10000}, Gem::Geneva::consumerModules())` (`courtier/GLauncherT.hpp`; also
  `consumerProvider<T>()` for the role of a process, `ensureProcessConsumer<T>()`). The struct names
  the mnemonic (`MNEMONIC`), so struct and consumer cannot be mismatched, and a misspelt member does
  not compile. The structs are `GStdThreadConsumerConfig`, `GWebsocketConsumerConfig` and
  `MPIConsumerConfig` (`courtier/consumers/G*ConsumerConfig.hpp`; none includes a network or MPI
  header). Development snapshots of the redesign had a `ConsumerSpec`
  with one field per option of every consumer and a function `buildConsumerSetup()` returning a
  `ConsumerSetup`; `Gem::Courtier::ConsumerSpec` (`courtier/GConsumerSpec.hpp`) is now a mnemonic
  plus a `std::any config` (empty: the family's defaults), for a mnemonic known only at run time,
  `buildConsumer()` returns the consumer, and a provider reads the struct with
  `Gem::Courtier::configOf<config_type>(spec)`, which names both types when they differ.
- **The batch consumer evaluates a whole batch at once through an evaluation backend**
  (`--consumer batch`, always built). The problem contributes a marshaller
  (`Gem::Courtier::Batch::GEvaluationMarshallerIT<item, scalar>`: `pack()`, `unpack()`, several
  results and one failure per item; for geneva's individuals `Gem::Geneva::GGenomeMarshallerT`,
  registered with `Gem::Courtier::Batch::registerMarshaller<m>()` or a module's
  `marshallerManifest<m>()`); the launcher builds the consumer like any other, after checking that
  a marshaller for the item type is there. The backend is found by name in a registry
  (`registerBackend<b>(name)`), named by the key `backend` of `config/GBatchConsumer.json`; each
  backend reads a file of its own. Shipped: `cuda` (with the CUDA toolkit; `config/GCUDABackend.json`:
  `kernel_path`, `kernel_entry`, `device_id`, `block_x`; what the kernel asks of the problem --
  definitions, threads per item, shared memory per block, device memory per item -- is
  `GCUDAKernelNeedsI`, which a marshaller implements beside its marshaller interface) and
  `program` (one call of an external program per batch, the documents of
  `docs/external-program.md` with `n_individuals` the batch size; `config/GProgramBackend.json`).
  A marshaller of one scalar refuses a genome with parameters of another type, and a batch of
  items of several layouts, instead of leaving parameters out. A marshaller may name the
  containers a row holds (`packedContainers()`); they are packed contiguously in that order by a
  plan made when the layout changes, and `containerTable()` tells the
  backend where each lies. A CUDA kernel gets the number of
  results per item as its last argument and writes them row-major; for several results a kernel
  that does not declare it is refused. A backend of one's own is
  registered from `main()` or shipped as a module (`backendManifest<b>()`, kind
  `courtier.backend`, loaded with `--module`), and writes its file under `--update_configs`
  (`materializeConfigFile()`). `GExternalEvaluatorIndividual` evaluates its candidate through the
  program backend's code, as a batch of one; the parameter document of `--evaluate` is the
  program backend's and no longer carries `iteration`, `is_dirty`, `has_errors`, `isValid`,
  `transformationPolicy`, `type` or the last `results` (an evaluator that read them reads the
  documents of `docs/external-program.md`). A `rawResult` of `NaN`, as Python writes it, fails its
  candidate alone. `geneva/testing/GBatchParityTests.hpp`
  (`checkBatchParity<T>()`) checks that a marshaller and its backend give the results of
  `evaluate()`. Module ABI version 8. Migration from the GPU consumer
  (the old names are gone, without aliases):

  | Old | New |
  |---|---|
  | `--consumer gpu`, `"consumer": "gpu"` | `--consumer batch`, `"batch"`; the backend `cuda` is the default |
  | namespace `Gem::Courtier::GPU`, `courtier/gpu/` | `Gem::Courtier::Batch`, `courtier/batch/` |
  | `GGPUEvaluableIT<item, scalar = double>`, `flatten()`, `scatter(items, results, time)` | `GEvaluationMarshallerIT<item, scalar>`, `pack()`, `unpack(items, batch, time)`; the four CUDA hooks on `GCUDAKernelNeedsI` |
  | `GGPUDeviceBackendIT`, `GGPUMarshallerHandle`, `GPUScalarKind`, `BackendKind`, `makeBackend()`, `backendAvailable()`, `LaunchConfig` | `GEvaluationBackendIT<scalar>` (`initialize(marshaller)`, `evaluate(batch)`), `GMarshallerBase`, the registry; `KernelSpec::block_x` |
  | `GGPUConsumerT`, `GGPUConsumerProviderT`, `GGPUConsumerConfig`, `config/GGPUConsumer.json` | `GBatchConsumerT`, `GBatchConsumerProviderT`, `GBatchConsumerConfig` + `GCUDABackendConfig`, `config/GBatchConsumer.json` + `config/GCUDABackend.json`; the value `CUDA` of `backend` is `cuda` |
  | `GPU_CONSUMER_CONFIG_FILE`, `GPU_CONSUMER_BLOCK_X` | `BATCH_CONSUMER_CONFIG_FILE`, `CUDA_BACKEND_CONFIG_FILE`, `CUDA_BACKEND_BLOCK_X` |
  | `GBaseGPUMarshallerT`, `registerGPUMarshaller<m>(target, file)`, `GGPUMarshallerProviderT`, `marshallerManifest<m, TARGET, PATH>()` | `GGenomeMarshallerT`, `registerMarshaller<m>()`, `GMarshallerProviderT<m>`, `marshallerManifest<m>()` |
  | `libgemfony-geneva-gpu.so` | `libgemfony-geneva-batch.so` |
  | `BUILDGPUCONSUMER`, `GEM_BUILD_WITH_GPU_CONSUMER`, `GENEVA_GPU` | `BUILDCUDABACKEND`, `GEM_BUILD_WITH_CUDA_BACKEND`, `GENEVA_CUDA_BACKEND` (same values) |
- **The networked protocol is two-layered: courtier frames, Geneva messages.** Courtier owns
  a closed frame vocabulary (`GFrameKind`: hello / pull / work / result) plus the per-slot
  `GProcessingOutcome` it reconciles on, and nothing else. The end of a run is said by the transport's close, not by a frame: the
  `shutdown` frame, Geneva's `terminate` command and `GWireProtocolT::shutdownTag()` are gone. What
  a message *means* is Geneva's: a numeric tag (`geneva_command`: `evaluate` / `evaluation` /
  `evaluated_and_modified`) and a per-command payload, both relayed by courtier without
  interpretation. A library plugs its own answers in by specializing
  `Gem::Courtier::GWireProtocolT<work_item_type>`; courtier links no Geneva code and knows no Geneva
  vocabulary.
- **A processed item returns its RESULTS, not a hollowed-out copy of itself.** The ordinary
  return is an `evaluation` carrying the computed result store plus the invalidity --
  a few hundred bytes whose size does not grow with the individual, its parameters or any
  data the problem definition carries. A worker that genuinely modified the genome answers
  `evaluated_and_modified` with the whole individual instead; the choice is a message type,
  so the per-item `setReturnFullIndividual` flag, the `genome_omitted` encoding and the
  entity/genome member-group split it forced are all **removed**.
- **The shared genome layout is sent once per client** and referenced by a content id
  thereafter. Interning is source-side only: a worker always inlines what it sends back.
  Checkpoint/file serialization stays self-contained (full layout by value).
- **Each consumer has a configuration file of its own, and every key of it is an option** (a
  breaking change for command lines, scripts and installations): `--update_configs` writes
  `config/GStdThreadConsumer.json`, `GWebsocketConsumer.json`, `GMqttConsumer.json` and
  `GMPIConsumer.json`; a consumer started without a choice in code reads its file (written with the
  defaults if absent), and an option given explicitly wins over it. The consumers are called
  `threads` and `websocket` (were `stc` and `beast`; the modules `libgemfony-geneva-threads.so`
  and `libgemfony-geneva-websocket.so` -- remove the old ones from an installation; a build tree
  drops them at its next configure); an old name is refused with the new one. The launcher
  registers the options of the chosen consumer only, and `--help` lists them (another consumer's:
  `--consumer <name> --help`). An option every consumer has carries no prefix, a transport's own
  one the consumer's name. `config/GNetworkedConsumer.json`
  is gone: its limits are in each networked consumer's file, which also holds the size of the
  buffer of late returns, an algorithm's keys before.

  | Before | Now |
  |---|---|
  | `--consumer stc`, `--consumer beast` | `--consumer threads`, `--consumer websocket` |
  | `--n_worker_threads`, `--beast_n_listener_threads`, `--mpi_n_handler_threads` | `--n_threads` (the evaluating threads of `threads`), `--n_server_threads` (the server threads of the networked consumers) |
  | `--beast_`, `--mqtt_`, `--mpi_` + `ping_interval`, `prefetch_depth`, `parallel_evaluations`, `first_contact_limit`, `reconnect_limit`, `serialization_mode` | the same without prefix: `--ping_interval`, ... |
  | `--beast_ip`, `--beast_port`, `--beast_listen_address`, `--beast_verbose_control_frames` | `--websocket_ip`, `--websocket_port`, `--websocket_listen_address`, `--websocket_verbose_control_frames` |
  | `GNetworkedConsumer.json`: `reclaim_lease_ms`, `give_up_window_ms` | gone; the algorithm's `submission` block (see "Failing clients" below) |
  | an algorithm's `late_return_ttl`, `late_return_cap_factor` | the networked consumer's `late_return_capacity_factor` (late returns no longer age) |
  | `GNetworkedTimeoutConfig`, `applyTimeoutConfig()`, `NETWORKED_CONSUMER_CONFIG_FILE` | `GNetworkedConsumerConfig` (the base of the networked consumers' structs), `applyNetworkedConfig()`, each struct's `CONFIG_FILE` |
  | `GBaseConsumerT::enableLateReturns(cap, ttl_rounds)`, `getLateReturns()` | gone; late returns are kept per submitter by its policy, `getLateReturns(submitter)` |
  | file keys `nThreads`, `clientPrefetchDepth` | `n_threads` (of a networked consumer `n_server_threads`), `prefetch_depth`; a file that holds an old key is refused, as a rule with the new name |
  | `GPeerSessionT::SessionHooks` `getPayloadItem`, `putPayloadItem`, `failPayloadItem`, `checkServerStopped`, `serverSignOn`, `clientSpoke` | `get_payload_item`, `put_payload_item`, `fail_payload_item`, `check_server_stopped`, `server_sign_on`, `client_spoke` |
  | `GPeerHandlers` `onOpen`, `onMessage`, `onClosed` | `on_open`, `on_message`, `on_closed` |
  | `GPeerClientOptions` `firstContactLimit`, `reconnectLimit`, `prefetchDepth`, `parallelEvaluations`; `GMPIPollTiming` `pauseMin`, `pauseMax` | `first_contact_limit`, `reconnect_limit`, `prefetch_depth`, `parallel_evaluations`; `pause_min`, `pause_max` |
- **Failing clients: the time limits are the algorithm's.** A lost client is noticed by its
  connection (every transport keeps signs of life), and what it held is handed out again at once.
  For a client that hangs inside an evaluation while its process answers, a networked consumer
  measures the return times of each submitter (a sliding window of at least 100 and at least the
  submitter's largest batch, from the hand-out of an item that returned to its result) and calls an item
  overdue after a factor times their longest, median or mean. There is no limit before the
  submitter has completed a batch or half of its largest batch has come back, and no limit is below
  two keep-alive intervals: with websocket's default `--ping_interval` of 15 s that is 30 s, so for
  evaluations far below 30 s the time rules do not act, and a hanging client whose process answers
  costs one wait of about 30 s; a lower ping interval shortens it. What happens is the submitter's
  policy, `GSubmissionPolicy`, a block `submission` of every algorithm's settings (settable in the
  file entry by entry or in code as a whole struct; it belongs to the job, so a resumed run keeps
  its job's). Three presets: `allValues()` (CGD, Nelder-Mead, and the population algorithms that
  take no late result -- generalized annealing, PSO 2011, sep-CMA-ES, ant colony): the batch waits
  for all, an item overdue after 3 x the longest return time goes out once as a copy to another
  client (never to the one that holds it, and after the items that have not left yet), and then
  the consumer waits, with one line about the wait at a growing interval; `population()` (the EA
  and its relatives, the swarm): a batch closes once 90 % of it is evaluated and every open item is
  overdue after 3 x the median, the open items' results come later as late returns, which only
  this run takes; `grid()` (the parameter scan, in every mode): as all values, but an item is given
  up after its copy, and the scan goes on with a logged gap that the late result fills. A batch may
  close early only when its submitter keeps late returns. The numbers were measured with up to
  400 websocket clients (a share of 0.9 went on about ten times faster than waiting for all and
  lost no result; one copy recovered a hanging client every time, more only copied slow items).
  Further fields: `overdue_after` (a time the user states, as hh:mm:ss, mm:ss or seconds like
  every other time setting; it replaces the estimate and gives an item up after its copies), `on_copies_used_up` (`WAIT` or `GIVE_UP`) and `max_failed_retries`.
  The wait for a batch also ends at a stop request, the termination file and the end of
  `max_duration`: the algorithm then halts with its final checkpoint. The old keys
  `reclaim_lease` and `give_up_window` are gone (a file that holds them is refused), and so are
  `late_return_max_age` (late returns no longer age; the store's capacity bounds them) and the
  treatments `adaptive` / `fixed` / `wait_indefinitely` of 1.x. A client ends `client_end_grace`
  (60 s) after it knows the run is over, if an evaluation still runs: an external program is asked
  to stop (the program backend's and the external evaluator's end at a stop request by default,
  `end_on_stop_request`); a function in the process cannot be stopped, so the process leaves with
  exit code 0 after an announced end (an MPI rank finalizes MPI first, so the job ends with 0) and
  with 1 when the server was lost or the client cannot read what it sends (the two use a different
  `serialization_mode`, say). An external program can be ended by an `output_silence_limit`.
- **A submitter can demand that its items do not change while they are processed** (behaviour
  change, source-breaking for code that writes through the internal spans). A pre- or post-processor
  may change the individual it runs on; conjugate gradient descent, Nelder-Mead, the error
  estimation and the parameter scan then worked with values of other points than those they
  submitted. In detail:
  - `GSubmissionPolicy::content_may_change` (default `true`) is set by the algorithm for each of
    its submissions; it is no key of a configuration file. The four algorithms above set it to
    `false`; an algorithm of your own does so by overriding `demandsUnchangedItems_()`. It travels
    with the item, so it holds on threads, in a batch and on a client alike, and it ends with the
    submission: the next algorithm of a chain does not inherit it.
  - Under the demand every function of a genome that writes a value or the layout throws in the
    individual's processing, before it changes anything. The evaluation fails like any other:
    `cgd`, `nm` and `errors` end early, the scan leaves the point out. A copy made in the
    processing (`clone()`) may change freely.
  - A post-processor allowed for one of the four by name (`allowPostProcessingFor("cgd")`) is
    refused before the first algorithm of the chain starts; one allowed with `"all"` does not run under them, and one
    log line per run says so. *Migration*: name the algorithms it is for.
  - Without the demand the change is recorded, no longer found by comparing values, and a worker
    returns the whole individual when a processor wrote to it, also with the values it had. A client
    with an item processor of its own (`setItemProcessor()`) that begins and completes the
    processing in two steps now returns a change as well; before, the server kept the old
    parameters with the new results.
  - What a client's own item processor (`registerItemProcessor()`, `setItemProcessor()`) changes
    before or after it calls `process()` counts as a change in the processing. One that evaluates a
    copy takes its results with `absorbResultsFrom()`, not by loading the copy.
  - Work items have no move assignment any more: an assignment from a temporary copies, and may be
    refused. *Migration*: an item type of your own that writes
    `operator=(X &&) noexcept = default` drops the `noexcept`; a refusal would end the program.
  - `internalDoubleValues()` and its three siblings are read-only. *Migration*: who writes through
    them asks `Genome::writableInternalValues<T>(ind)`, a function beside the class, at the place
    where it writes.
  - A work item type of your own calls `beforeContentChange_()` in every function that changes
    what its results are computed from. Not covered are a `const_cast`, a span or reference fetched
    before the processing and kept, and data members (of an individual, too) whose class does not
    call it.
- **A websocket client that finds no work waits at the server instead of polling.**
  The server keeps the request and answers it when an item becomes available; one waiting client
  is woken per item, the one that has waited longest first. A client thus gets its next item as
  soon as there is one, and idle clients cause no traffic beyond the keep-alive. Measured with
  400 clients on one host, an iteration took 1 to 8 ms longer than its evaluations, where the
  fixed pause used to add 70 to 200 ms; 360 idle clients cost the server 0.4 % of a core. `mpi`
  clients now do the same (next item).
- **The MPI consumer works as the websocket consumer does.** Its client waits at the submitter when
  there is no work (the pause of 50 to 200 ms after NO_WORK, and the cost it added to every
  iteration, are gone) and fetches the next item while it evaluates the current one. A client opens when the submitter's consumer has started: the consumer
  greets every client rank, and `--first_contact_limit` (seconds, default 0: as long as it runs)
  bounds the wait for it. A submitter without a client rank (a program started as one process, with
  or without the launcher) refuses to start, says how the program is started, and ends with a
  non-zero code; it used to wait for ever. A client honours its time and item limits and a close
  request, which had no effect on an MPI client before: it sends the results of the evaluations that
  run and leaves; the submitter goes on with the others and hands out again what it held. When the
  last client has left while work is open, the submitter logs an error and requests a stop: the run
  ends with its best result so far and a final checkpoint. At the end
  of a run every client is told; nothing waits for an answer to that close (a close proves
  nothing; what a client held is put back by the lease). A send that is still under way when the
  work ends (a large item for a rank that has left, say) is waited for up to 2 s
  (`MPI_PEER_DRAIN_GRACE`) and then given up. The consumer answers
  `connectedClients()` (the clients that have asked for work), so the launcher's
  `--wait_for_clients` works for MPI. The default depth is 2 for MPI and 1 for websocket. The submitter serves waiting requests oldest
  first and does not ask whether their client is evaluating. While items are pending no request
  waits, and one sent ahead takes an item nobody waits for; but when fewer items become available
  than requests wait (between iterations, or when items are put back), or a new request comes while
  waiting ones are being woken, a request sent during an evaluation can take an item while an idle
  client waits for the next one. A submitter whose consumer is destroyed without having been started
  tells its clients that the run has ended, and they end at once; so does a submitter whose side of
  a client fails (a failed MPI poll, a session that cannot be made, the end of its work before a
  close went out): no client is left waiting for a submitter that has gone. The ranks keep signs of
  life: `--ping_interval` (seconds, default 15; 0: off) is set on the submitter and named to
  every client when it is greeted; each side sends an empty message to the other that often, and a
  rank not heard from for more than twice that long is lost. A lost
  client's items are handed out again and the run finishes with the others; a client whose
  submitter is lost ends. MPI_Finalize would wait for a lost rank, so the job is then ended
  (MPI_Abort, exit code 1) where MPI would be finalized; a program that initialized MPI itself is
  told so in the log. A client whose submitter ends without starting its consumer and without
  telling it (a program that exits before it builds its consumer) waits until the job is ended.
  Before 2.0, a worker ended after 120 s without word from its master. A message is limited to INT_MAX bytes (about 2 GiB): an item that
  would be longer fails where it is handed out, a result that would be longer comes back flagged;
  the connection, and the run, go on. Options: `--mpi_asyncReq` is removed --
  `true` is now `--prefetch_depth 2` (the default), `false` is `--prefetch_depth 1`;
  `--parallel_evaluations` (default 1) says how many of the items held are evaluated at once;
  `--n_server_threads` is the number of threads the submitter's sessions run on, default 2 (it
  was one per hardware thread; 0 still means that), and one more thread polls MPI for every client;
  `--mpi_cleanSessInterval` is removed. In `MPIConsumerConfig`, `useAsyncReq`,
  `masterCleanSessIntervalMSec` and `nHandlerThreadsRecommendation()` are replaced by
  `clientPrefetchDepth`, `clientParallelEvaluations` and `clientFirstContactLimit`. `GMPIConsumerWorkerNodeT` is a `GPeerClientT` and must be held by a
  `std::shared_ptr`.
- **One keep-alive for both ends of a websocket connection, set by the server.**
  `--ping_interval` (default 15 s) applies to the server and to the client; the server names
  its value in its first message, and on a client the value holds until its server has named its
  own: after that much silence a ping is sent, and after twice as much without any inbound data the
  connection is closed. The same limit bounds the
  websocket handshake and the close handshake, so a peer that has stopped answering cannot hold
  a connection or a thread. A client answers pings while it evaluates, and both ends answer them
  while they encode or decode a message (neither does that on the thread that moves the
  connection's bytes), so an evaluation, and the encoding of a message, may take any length of
  time. A connection is accepted, opened and kept alive while every session thread of the server
  is busy: the server takes a new client on, and answers its handshake and its pings, on the
  threads that move the bytes. There is no limit on the size of a message. Without the keep-alive
  (an interval of 0) a lost client is not noticed by the transport; its items go out again as
  copies once they are overdue by the submitter's time limit.
- **The number of threads of the websocket server** is set with `--n_server_threads`
  (default 4; 0 means one per hardware thread), as in 1.11; the server runs its sessions on as
  many threads again.
  Development snapshots of the redesign ignored these options and ran one io thread per hardware
  thread. Measured with 400 websocket clients and evaluations of 10 ms, an iteration took 25.8 ms
  with 4 threads, 26.8 ms with 2 and 26.5 ms with 8; the server needed 1.4, 1.1 and 2.4 cores.
- **The asio consumer is removed; the websocket consumer takes its place.** A program started
  with `--consumer asio` or with an `asio_*` option is refused like one with any unknown consumer
  or option. Use `--consumer websocket` with the same host and port options under their websocket
  names: `--websocket_ip`, `--websocket_port`, `--serialization_mode`, `--n_server_threads`
  and `--prefetch_depth`. Code that built the consumer from `GAsioConsumerConfig` uses
  `GWebsocketConsumerConfig`, whose members are the same but for `maxReconnects`.
  `--asio_maxReconnects` (attempts of one exchange, about 7 s by default) has no counterpart; see
  the next item. The key
  `session_timeout_ms` of the networked timeout configuration (the asio server's limit on one
  exchange) is gone; the websocket keep-alive covers a client that falls silent, and
  `--update_configs` drops the key from an existing file. The classes `GAsioConsumerT`,
  `GAsioConsumerClientT` and `GTcpAcceptingConsumerT`, the constants `GASIO*` and the frame's
  announced peer id (`GCommandContainerT::setPeerId()` / `peerId()`) are gone with it.
- **The websocket server listens on an address of the user's choice.** `--websocket_listen_address`
  (`GWebsocketConsumerConfig::listenAddress`) names the IP address, IPv4 or IPv6, that the server
  listens on: 127.0.0.1 for clients that come through an ssh tunnel, or the address of one
  interface. The default, 0.0.0.0 (every IPv4 interface), is where the server always listened
  before. An address that is no IP address, or of no interface of the host,
  ends the server's start with an error that names it. `--websocket_ip` stays the address under which
  the clients reach the server. Geneva assumes a trusted network (INSTALL, "Distributed runs need
  a trusted network").
- **A websocket client connects again.** It may be started before its server: a failed attempt
  is followed by another after a pause that grows from 0.25 to 30 s, until
  `--first_contact_limit` seconds (default 0: no limit) pass without contact (the server's
  greeting). A client whose connection is lost (reset, closed by the server, or cut
  by the keep-alive) connects again until `--reconnect_limit` seconds (default 600; 0: no
  limit) pass since the end of the last connection that had contact; a limit that runs out ends it
  with an error. It sends again, once, the results the server may not have read, evaluates what it
  holds, and delivers the results on the next connection; the server drops a result it already
  has, or one of another server process. This is best effort: a result a client still holds when
  it ends is dropped, and the server hands its item out again.
- **A websocket client evaluates one item at a time unless told otherwise.** It has two
  numbers: `--prefetch_depth` n, how many items it holds at once (those evaluated and those
  fetched ahead, so that the transfer of the next item overlaps the evaluation of the current
  one), and `--parallel_evaluations` m (`clientParallelEvaluations`), how many of them it
  evaluates at the same time -- 1 by default, from 1 to n. A client with a depth above 1 used to
  evaluate as many items side by side as its depth; it now evaluates them one after the other.
  `--parallel_evaluations` set to the depth gives that back. In `GPeerClientOptions` the
  member `computeWidth` (0: as many as the depth) is now `parallelEvaluations` (default 1); m
  above n, or 0, is refused when the client is built.
- **A socket server lives as long as it is referenced.** Dropping the last reference stops and
  tears down the server; `stopServer()` joins the io threads and frees the listening port.
- **A websocket server tells its clients that the run has ended.** `stopServer()` closes every
  connection with the close code 4000 (`CONSUMER_CLOSE_CODE_RUN_ENDED`), also those of clients that
  evaluate or wait for work, and waits for the connections to end, at most a grace
  (`WEBSOCKET_CONSUMER_STOP_GRACE`, 10 s; the second argument of the consumer's constructor). A
  client that is told so ends. A client that reaches a time or an item limit starts no further
  evaluation, sends the results of those that run as they finish, and closes when none runs; the
  server keeps these results (the processed count may pass an item limit by them). A client that
  is still connecting when a limit is reached gives the attempt up. Both ends close with 1000
  (normal), 1011 (error) or 4000 (end of the run); a close proves nothing about what the other
  end received, and nothing waits for an answer to it.
- **A failure stays with the item it belongs to.** An evaluation that throws on an MPI worker no
  longer ends the worker's rank; the item comes back flagged. Every message has a head that is
  read first and names the item; a message whose head cannot be read ends the connection. A
  client that cannot read an item returns it as failed and stays; the server sends it its blobs
  anew. A server that cannot read a result fails its item. A result that cannot be
  applied to its item marks the item as failed, and so does an item that the server cannot encode
  for a client, or whose result the client cannot encode or return (the client then sends the
  outcome alone, marked as failed, and stays). In each case the algorithm decides what happens to
  the item, as it does for any failed evaluation.
- **The consumer executes, the algorithm decides.** `processBatch()` returns a `GBatchOutcome`: per
  slot evaluated, error reported (each attempt with its message, exit status or signal, the end of
  the program's output and its duration -- also for a call of the program backend that failed as a
  whole), outstanding or given up, and whether a halt criterion ended the wait. A call of a batch
  backend that throws is made once more by the batch consumer; a batch that still cannot be
  evaluated (also one whose items do not fit together, or whose backend cannot be made) fails its
  items with the reason, the batch consumer never throws to the algorithm; an item is retried only by its
  policy's `max_failed_retries` (Nelder-Mead's and the scan's own keys of that name moved into the
  block), and each attempt starts from the item as it was submitted, before its pre-processor ran.
  `SubmissionStatus`, `OnUnresolved::CLONE`, the clone template, `max_resubmissions`,
  `getSubmissionPolicy_()`, `reapsLateReturns()` and the old presets of `GSubmissionPolicy` are gone. The
  algorithm base repairs the slots without a result during the submission (`repairSlots_()`, which an
  algorithm overrides that knows better) and settles the outcome: an algorithm that needs every value (CGD,
  Nelder-Mead) ends early at a slot without a result and hands on the best individuals it recorded -- or, with
  the setting `on_unresolved` `END_RUN`, ends the run with an error; a population algorithm (the meta-EA
  included) fills such a slot with a copy of an evaluated sibling, the siblings taken in turn; the scan leaves
  it as a gap. A parent of the EA ends the algorithm early when its evaluation reported an error; one that is
  merely late is replaced. An evaluation a repair asks for is counted and stays within
  `max_evaluations`. A
  submission of which nothing could be evaluated ends the algorithm early, never the process.
  GOptimizer records every algorithm of its chain that ended early (`earlyEnds()`) and names them
  at the end of the run. Late returns that duplicate a result that came in time are counted apart
  (`lateDuplicateCount()`) from those that are lost. The algorithms' own code for failed items is
  gone (`requireCompleteEvaluation_()`, `discardUnusableItems_()`, the failed-vertex case of
  Nelder-Mead).
- **A submitter may repair the slots without a result during its submission.** `processBatch()` takes
  an optional callable, `repair(items, outcome, more_rounds)`. It is called when no slot is left to
  retry and some have no result, and for each of them leaves the slot, puts an evaluated item in, or
  changes or replaces the item and marks it due, which evaluates it in a further round (at most
  `GSubmissionPolicy::max_repair_rounds`, 3; set in code, no key). Without the callable everything is
  as before. The outcome says which slots were filled (`GSlotOutcome::filled`) and which had nothing
  to evaluate (`SlotState::NOT_DUE`, reported as `EVALUATED` before).
- **A warning says when evaluations probably hang.** While a batch waits without a limit, or with one
  that nothing acts on, and an evaluation runs more than ten times as long as the longest finished
  one, the log says so once per batch and names the setting `overdue_after`. Nothing is given up
  because of it.
- **A batch ends at once when its last open item comes in after others were given up.** It returned up
  to half a second later, so a scan, and every algorithm with `overdue_after`, lost that time in each
  such batch.
- **A warning says when hanging evaluations have used up the clients.** When items wait for a client
  while every connected client holds an overdue item, the log says so once per batch: how many
  clients, for how long, and what helps -- more clients, a stop request, a limit in the evaluation
  itself, an external program's `evaluation_time_limit`; `overdue_after` does not help there. Nothing
  is ended because of it.
- **A retry or a repair does not hold a batch that may close early.** With `min_evaluated_share`
  below 1, an overdue item is given up in every round after the first. The limit comes from the return
  times there are, also when most of the first round reported errors; without any, no further round is
  begun: a failed item is not retried, and the repair can only fill.
- **Only what a submission evaluated counts as evaluated in it.** The copies for failed slots come
  from the individuals that were due in the submission, and a submission none of whose due
  individuals could be evaluated ends the algorithm early; an individual that kept an earlier
  result (a chain's current state in the simulated annealing, a vertex of Nelder-Mead) is neither.
  A copy in a failed slot is no sample of its own: the EA's success rate (`ONE_FIFTH`, `CSA`)
  leaves it out, as it leaves out a child made by cross-over (neither carries a parent id), and
  sep-CMA-ES ranks it behind every evaluated offspring, so that it takes no weight while mu of them
  are evaluated; the selection of the EA keeps it as any individual. With fewer than mu evaluated,
  sep-CMA-ES leaves its distribution as it is. The archive of ACO does not take such a copy, and a
  seed of it that fails is drawn anew. A particle of PSO 2011 that fails goes to its own personal
  best (kept as an individual now), a start point that fails is drawn anew. The same holds for the
  swarm, whose particle also keeps its neighborhood and its velocity. Checkpoints of both algorithms
  written by earlier builds do not load. A neighborhood none of whose start points can be evaluated takes
  copies from the others, with a warning, and the run goes on. An algorithm that cannot go on for a
  reason of its own ends early with `endEarly_()`.
- **A random start parent whose evaluation reports an error is drawn anew** in the same iteration
  (behaviour change of the EA and the meta-EA), within `max_repair_rounds` and `max_evaluations`; if every
  round fails, a copy of an evaluated individual takes its place. Before, it ended the algorithm in
  iteration 0, so an objective with NaN in a small part of the search space often did not start. A
  start individual that was given -- by the program, or by the algorithm before in a chain -- still
  ends it early. An `evaluate()` without a value can return `worstCase()` instead of NaN.
- **A failed proposal of the simulated annealing leaves its chain where it is.** Its slot holds the
  chain's own current point, not a copy of another chain's proposal, which could move the chain
  there. A start point whose evaluation fails is drawn anew and evaluated in the same iteration.
- **Several submitters may use the batch consumer at once**; their batches are queued to one
  evaluation thread.
- **The batch path keeps the processing contract of a CPU consumer.** A marshaller begins each
  item's processing in `pack()` (`beginProcessing()`: the item's pre-processor runs before the
  backend sees its values) and completes it in `unpack()` (`completeProcessing(results,
  evaluation_time)`: the post-processor runs after). `unpack()` takes the time of the batch's
  evaluation as a third argument, and each item reports it as its processing time; an item
  whose processing fails fails alone. `process(results)` refuses an item whose processing was
  begun so. `GGenomeMarshallerT` does all this for geneva's individuals.
- **`GGenomeMarshallerT::pack()` gathers a large batch on several threads** (a pool of the
  marshaller); the pre-processors of distinct items may run concurrently, as under a multi-threaded
  CPU consumer.
- **A batch may hold up to 2^24 items** (`GNetworkedConsumerT::maxBatchSize()`); a larger span
  is refused with a fatal error. Submit it in several batches.
- **The EA post-optimizer always refines inline.** `GEvolutionaryAlgorithmPostOptimizer`
  is constructed from the inner-EA config file alone; the former `execMode` constructor
  parameter and `setExecMode` / `getExecMode` have been **removed** (the nested
  refinement never submits to the process consumer, so there was no mode to select).
- **An MQTT consumer: `--consumer mqtt`.** Server and clients talk through an MQTT 5 broker
  instead of a port of the server's: `--mqtt_ip` and `--mqtt_port` name the broker (default
  127.0.0.1:1883), `--mqtt_topic_prefix` the prefix of the topics (default `gem`; runs that share a
  broker use different ones). `--prefetch_depth`, `--parallel_evaluations`,
  `--first_contact_limit`, `--reconnect_limit` and `--serialization_mode` work as
  their `websocket` namesakes. Every connection has an MQTT client of its own at both ends: a lost
  broker connection ends the connection, and its client connects again, as with `websocket`; the
  broker's will of a process that died or hangs ends the other end, and its items go back.
  `--ping_interval` (default 15 s) is each end's MQTT keep-alive; a client keeps its own
  value (it is fixed when it connects) and says so in its log when its server names another, so
  set it alike on both sides. A client may start long before its server: it waits without a
  limit by default (`--first_contact_limit` 0), joining again after two keep-alive intervals
  without an answer and a pause that grows to 30 s (as `websocket`'s does after a failed attempt),
  so it finds a server at most both of them after the server has started, about a minute at the
  defaults. An item travels as one packet of at most 2,000,000
  bytes; a larger one fails (`websocket` and `mpi` carry larger ones). No encryption and no login, as
  with `websocket`: the broker belongs on a trusted network and needs `set_tcp_nodelay` (`INSTALL`).
  With 402 clients it reached 71 % of `websocket`'s speed-up at evaluations of 10 ms and the same
  from about 1 s on. Built by default (`BUILDMQTTCONSUMER`, on or off); it needs Boost.MQTT5,
  part of every Boost Geneva accepts.
- **0 threads means the hardware threads assigned to the process.** `getNHardwareThreads()`
  counts the hardware threads the process may run on -- on Linux its affinity mask, so a job that
  a batch system or `taskset` gives 4 cores of a 64-core node gets 4 -- and every request for 0
  threads uses it: a `GThreadPool` (it started 2), an algorithm's `settings().n_adaption_threads` 0 and
  `n_adaption_threads` 0 (they set 2 with a warning; the 0 is now kept and resolved on the
  machine of the run), the meta-EA's orchestration pool, the thread-pool consumer, the session
  and I/O threads of the networked consumers and hap's producer threads (they counted all
  threads of the machine).
- **An algorithm uses one adaption thread per hardware thread by default.** `n_adaption_threads`
  (key and member) defaults to 0 (it was 2). A small problem may run slightly faster with a small
  fixed number (GQuickStart with 3000 iterations: about 30 % less time with 2); a lower number
  suits a host shared with clients or MPI ranks.
- **A `GThreadPool` refuses to wait for itself.** `wait()`, `setNThreads()` and
  `blocking_for_each()` called from a task of the same pool throw `gem_exception` (they could
  deadlock; from a task of another pool they run). `blocking_for_each()` on a pool whose
  destructor runs no longer hangs: it waits for the elements the pool still took and throws,
  naming how many were left out. A batch that a pre- or post-processor submits to the consumer that is
  evaluating its item is refused in the same way by the `threads` and the `batch` consumer, and the
  item fails with the reason. Likewise `GThreadGroup::join_all()` from a thread of the group
  and a `GCompletionLatch::count_down()` beyond the armed count throw `gem_exception` (they
  ended in a `std::system_error` and in a latch that never opened again).
- **A task may submit to its own `GThreadPool` while another thread is in `wait()` or
  `setNThreads()`.** The two waited for each other for ever; the call now waits for what the task
  submits as well.
- **`blocking_for_each()` waits for its running elements when `while_waiting` throws** and begins no
  further one; they went on working on the caller's items after the call had returned.
- **The longest time limit waits**: `pop_wait(std::chrono::hours::max())`, and so `push_wait()`,
  `GCompletionLatch::wait_for()` and `GThreadSafeKeyedStoreT::waitUntilEmpty()`, returned at once, as
  the limit overflowed the clock.
- **A log target that throws no longer ends the program.** `GLogger` writes the message and the reason
  to `std::cerr` and goes on with the other targets. `GEM_LOGEXIT` prints its message once on the
  console, also when no target is registered.
- **A parallel loop that hands a failure to the caller**: `GThreadPool::for_each_or_rethrow()` runs all
  elements as `blocking_for_each()` does, then rethrows the exception of the first failed element
  with its type; `blocking_for_each()` reports a failure and goes on.
- **A `GThreadPool` that Boost.Asio can post to** (`GThreadPoolAsio` in
  `common/concurrency/GThreadPoolAsio.hpp`, the only header of common that includes asio): an
  asio execution context that owns one `GThreadPool`. Its executor submits to the pool
  and never runs a handler inline, so `boost::asio::post()`, `dispatch()` and `make_strand()`
  work on it. A handler that throws ends the program, as on `boost::asio::thread_pool`. The
  destructor runs the handlers still queued, then joins the workers. The networked client
  decodes and evaluates on it (it used `boost::asio::thread_pool`).
- **`close()` of the preallocated queue keeps every item it accepted.** With
  `QueueBackend::PREALLOCATED`, an item whose `push()` was under way when `close()` came was
  reported as accepted, but a consumer could see the end of the stream before the item was
  stored, and the item stayed behind. Now an item is either stored before `close()` returns and
  then consumed, or refused, as with the default backend.
- **The experimental preallocated queue warns under GCC 15's standard library.** Selecting
  `QueueBackend::PREALLOCATED` (or naming `GPreallocatedMPMCQueueT`) with libstdc++ before
  GCC 16 gives a compiler warning: `std::counting_semaphore` there can lose a wake-up (GCC PR
  libstdc++/104928, fixed in GCC 16.1), so a blocked `push()` or `pop()` may never wake. The
  queue is not worked around; use the default backend, or GCC 16. On such a library the build
  registers the blocking tests of this backend only for the default one and says so at
  configure time.

## 6. Packaging: libraries and runtime-loadable modules

- **A new foundation library, `gemfony-weft`, carries Geneva's serialization engine, and
  Boost.Serialization has been removed entirely.** `Gem::Weft` (public headers under `weft/`)
  is a small, standalone serialization codec — an intrusive/non-intrusive `serialize` contract
  with a compact flat-binary codec (`BINARY`, the networked-wire default) and a
  human-readable JSON codec (`JSON`, the checkpoint default) — that depends on nothing from
  Geneva and only on Boost.JSON. It is the deepest layer of the collection: `gemfony-common`
  links it, and it is now Geneva's **only** wire and checkpoint codec. Geneva no longer links
  `libboost_serialization` (dropped from the build, the installed package, and the
  Debian dependency list). The change is transparent to problem code (`evaluate()` and the genome
  API are unaffected); a hand-written `serialize()` uses `Gem::Common::archive_named` /
  `archive_named_base` and a polymorphic wire/checkpoint type is registered with
  `GEM_REGISTER_ARCHIVABLE` (replacing `BOOST_CLASS_EXPORT`). The old Boost text/XML/binary
  serialization modes are gone; only `BINARY` and `JSON` remain. Downstream consumers link
  Weft automatically through the exported `Geneva::` targets.
- **Geneva's Boost link footprint is now Boost.JSON, Boost.ProgramOptions and Boost.Process.**
  Beyond Boost.Serialization (above), **Boost.Filesystem has also been dropped**: Geneva's own
  code uses `std::filesystem` throughout, and the plugin loader (Boost.DLL) is compiled with
  `BOOST_DLL_USE_STD_FS`, so it too uses `std::filesystem` / `std::system_error`.
  `Boost::filesystem` was removed from the library link lines, the `GEM_BOOST_LIBS` component
  list, the installed package, and the `libboost-filesystem-dev` Debian dependency. An
  installed Geneva library now links only `libboost_json`, `libboost_program_options` and, for
  starting external programs, `libboost_process` (Boost headers are still needed at build time,
  e.g. Boost.Asio/Beast for the networked consumers and Boost.DLL for module loading).
- **courtier depends on common (and so on weft) only.** `gemfony-courtier` no longer links `gemfony-hap`, so
  `Geneva::courtier` no longer brings `Geneva::hap` with it: a program that used hap through
  courtier links `Geneva::hap` itself. `Geneva::geneva` links hap directly and brings it as
  before. The demo work items `GSimpleContainer`, `GRandomNumberContainer` and `GFaultyContainer`
  (header `courtier/GDemoProcessingContainers.hpp`) are no longer part of the library: they are
  test code of courtier's own tests and are neither installed nor exported.
- **A project outside the tree finds Geneva with `find_package(Geneva)` only.** The installation
  no longer carries the modules that build the collection itself (`CommonGemBuild.cmake`,
  the modules it includes, and `IndependentBuild.cmake` with its `SETUP_BUILD_SYSTEM` macro),
  and no `FindGeneva.cmake`: `find_package(Geneva MODULE)` and the quickstart's fallback to it are
  gone, as every 2.0 installation carries the config package (`find_package(Geneva CONFIG)`;
  `GENEVA_ROOT` names the prefix as for any package).
- **A program built without CMake finds Geneva with pkg-config:** the installation has one file per
  library, `<libdir>/pkgconfig/gemfony-<library>.pc`; `pkg-config --cflags --libs gemfony-geneva` names
  all that a compiler needs (INSTALL, "Consuming Geneva from your own project", with a Makefile).
- **The package names the generic optimizer `Geneva::geneva-optimize`**, so that a project can run its
  module with it, for example in a test: `add_test(NAME MyModule COMMAND Geneva::geneva-optimize
  --individual $<TARGET_FILE:MyModule>)`.
- **Binary packages:** `cpack -G DEB` and `cpack -G RPM` in a build directory make a package of the
  installation that depends on the distribution's Boost (and, with the MPI consumer, Open MPI)
  development packages; the package name is `geneva-opt`, a pre-release tag follows a tilde in its
  version (`2.0.0~beta1`). The generator is no longer chosen from `lsb_release` (INSTALL,
  "c) Binary packages").
- **The Geneva library ships almost no concrete optimization individual.** The reusable sample
  problems live in `Gem::Geneva::Individuals` and are packaged next to the library (object
  libraries and loadable modules), not compiled into `gemfony-geneva`; there is no separate
  `geneva-individuals` library. The exception is `GDelayIndividual`, a benchmark individual
  that only sleeps: it is part of `gemfony-geneva`, so a program of yours that finds Geneva with
  `find_package(Geneva)` can measure the overhead of a consumer with it.
- **Individuals, optimization algorithms and evaluation marshallers can be shipped as
  runtime-loadable `.so` modules** (`GENEVA_DECLARE_MODULE` /
  `GENEVA_ADD_INDIVIDUAL_MODULE`, `individualManifest<>` / `oaManifest<>` /
  `marshallerManifest<>`, and courtier's `consumerManifest<>` for a consumer -- Geneva's consumers
  are such modules),
  loaded with `--module <path>.so` (repeatable) — or, for the one
  module that carries the optimization problem, with `--individual <path>.so`. Example loadable-oa's
  `README.md` is the reference author path for an algorithm module, example loadable-individual's
  for a problem.
- **Geneva installs a generic optimizer, `geneva-optimize`, into `<prefix>/bin`**
  (`CMAKE_INSTALL_BINDIR`, also when the `INSTALL_PREFIX_*` locations are set). It has no problem
  compiled in and runs the one a module brings, with every algorithm, consumer and option of a
  Geneva program. A plain name given to `--individual` (or `individual_module_path`) -- no
  directory, no extension -- names a module shipped with Geneva, `lib<name>.so` beside the
  libraries; a path names a module of one's own, as before. The modules of the library's
  individuals are installed there: `GExternalEvaluatorIndividual` (the problem is an external
  program, `docs/external-program.md`), `GFunctionIndividual`, `GLineFitIndividual` and
  `GNeuralNetworkIndividual`. So `geneva-optimize --individual GExternalEvaluatorIndividual`
  optimizes an external program without a compiler. The generic optimizers of the example
  loadable-individual (`GGenericOptimizer`) and of the quickstart (`GStarterGenericOptimizer`) are
  removed; the module examples and the quickstart's module are run with `geneva-optimize`, and the
  quickstart installs its module into `lib/`.
- **A module built with the installed package loads whatever build type its project has.**
  `GENEVA_DECLARE_MODULE` compiles it with Geneva's optimisation level, `NDEBUG` and sanitizer, on
  which the loader's compatibility check depends, and no longer with Geneva's warning flags or the
  flags its builder added (`CXXEXTRAFLAGS`).
- **A module load either succeeds or says exactly what is wrong with the module.** Two gates run
  before any of a module's C++ is touched: the toolchain-compatibility fingerprint
  (`GemCompat` — compiler, standard library, Boost, build-mode ABI switches and Geneva version,
  matched axis by axis) and the **module-ABI stamp** `GEM_MODULE_ABI_VERSION`, which covers this
  release's manifest layout, contribution-kind names and per-kind payload types. The stamp is
  what catches a module built against a different `common/GModuleManifest.hpp` within one Geneva
  version — something the version number alone cannot see. Beyond the gates, every other defect is
  a refusal naming the module and the fault rather than a silent partial load: a shared object with
  no manifest entry point, a manifest that advertises nothing, a contribution without its factory
  entry point, a contribution of a kind this program does not accept (previously skipped in
  silence; the refusal names the kinds it does accept),
  a mnemonic or device target that is already taken, and a module named with `--individual` that
  carries no individual. Module authors never write the stamp by hand — the manifest helpers, and
  the `GEM_MODULE_ABI_STAMP` initializer prefix for a hand-written multi-contribution manifest,
  supply it; the stamp also carries the size of a `GemContribution`. A contribution has a fourth
  member, `subject`, last: for a consumer, the item type its provider distributes
  (`typeid(...).name()`, written by `consumerManifest<>`); a hand-written entry of any other kind
  leaves it out (null). A consumer contribution without a subject, or for another item type, is
  refused before anything of the module is called. No contribution of a module is taken before all
  of them have been checked (a factory entry point, a kind this program serves, the item type of a
  consumer, a name that is taken), so a module refused for one of these registers nothing.
  The kinds whose contributions join a store under a name -- consumers, algorithms, GPU
  marshallers -- share one handler, `Gem::Common::storeContributionHandler()`, and with it two
  more checks: the provider's `getMnemonic()` must be the name of its manifest entry, and its
  `storeWitness()` must be the program's store (a program that loads modules is linked with
  exported symbols). For a module author this means: **`oaManifest<Factory, Name>()` states the
  algorithm's mnemonic as `Name`** (example loadable-oa: `"rsearch"`), no longer a free display
  name. The four author helpers share `Gem::Common::singleContributionManifest()`. A consumer
  provider's
  `catalogWitness()` is now `storeWitness()`, which `GProviderT` has as well;
  `GProviderStoreT<T, provider_type>` takes the provider's interface as an optional second
  parameter, and courtier's consumer catalogue is one. Module ABI version 7.
  The loader is `common/GModuleLoader.hpp`, which takes one handler per kind of contribution; Geneva
  uses it through `Gem::Geneva::loadModule()`.
- **Contribution kinds are names with the prefix of their library**: `"geneva.individual"`,
  `"geneva.oa"`, `"geneva.marshaller"`, `"courtier.consumer"` (the constants
  `Gem::Geneva::INDIVIDUAL_CONTRIBUTION_KIND`, `OA_CONTRIBUTION_KIND`,
  `MARSHALLER_CONTRIBUTION_KIND`, `Gem::Courtier::CONSUMER_CONTRIBUTION_KIND`). The numbers
  `GEM_CONTRIBUTION_*` are gone: common's manifest lists no kind of the libraries above it, and a
  program states at each load which kinds it accepts. A hand-written manifest names the constant
  (example loadable-gpu). Module ABI version 6.
- **An optimization-algorithm factory is now itself the provider the algorithm store holds.**
  `GOAFactoryT` implements `Gem::Common::GProviderT` directly, so the wrapper `GOAFactoryProviderT`
  is gone, and a factory joins the store the same way, under its own mnemonic, whether the
  algorithm is built in (`Gem::Geneva::registerOptimizationAlgorithm()`, via `GInitializerT`) or
  loaded from a module (via `oaManifest<>` and the module loader).
  Consequences for existing code: the per-algorithm factory types and their headers
  (`GEvolutionaryAlgorithmFactory`, `GSwarmAlgorithmFactory`, … and `geneva/oa/G*Factory.hpp`) are
  **gone**, `GParameterScanFactory` among them. The factory added nothing to the scaffold, so the
  factory *is* the scaffold: write `GOptimizationAlgorithmFactoryT<GTheAlgorithm>` where the old type
  name stood, and include the algorithm's header and `geneva/oa/GOptimizationAlgorithmFactoryT.hpp`;
  a user-written factory that derived from one of the removed types derives from the instantiation
  instead. `GOAFactoryT` gains `provide()` and a `final` `name()` (the provider-interface
  spelling of `algorithmName()`).
- **An algorithm states its identity once, on itself.** Next to `class_name` and
  `oa_algorithm_name` an algorithm declares its command-line mnemonic,
  `static constexpr std::string_view oa_mnemonic = "foo";`; the factory scaffold, the module
  registration and `GOptimizationAlgorithmBase::algorithmMnemonic()` (new) read it there. The
  personality traits carry per-individual scratch only: their static `nickname` and the virtual
  `GPersonalityTraits::getMnemonic()` are gone, and `GOptimizationAlgorithmFactoryT` has no second
  template argument. `GPositionPersonalityTraits` is concrete, and the algorithms whose individuals
  need nothing beyond their position install it directly, so the traits classes of Nelder-Mead,
  CGD, ACO, GSA, the parameter scan and SPSO2011 (`G*_PersonalityTraits`), the scaffold
  `GAlgorithmPersonalityTraitsT` and SPSO2011's `setParticle()` / `getParticle()` are gone, and
  the empty `GSimulatedAnnealing_PersonalityTraits` is gone; a
  checkpoint names its algorithm in its own first field, so algorithms sharing a traits type are
  told apart there. For a module author (example loadable-oa): add `oa_mnemonic` to the algorithm
  and, if its individuals need no state of their own, name `GPositionPersonalityTraits` as its
  `personality_traits_type`, drop the traits class and its `GEM_REGISTER_ARCHIVABLE`. Personality
  traits are part of a checkpoint, so checkpoints of those seven algorithms written before this
  change do not load. `GMetaEvolutionaryAlgorithm` now reports its own name.
- **The mnemonic replaces the personality type.** `oa_personality_type` and
  `getAlgorithmPersonalityType()` are gone; everything that read them reads the mnemonic.
  An algorithm is named by its mnemonic: `"PERSONALITY_EA"` becomes `"ea"`, `"PERSONALITY_SWARM"`
  becomes `"swarm"`, and so on (the meta-EA still shares the EA's key, `"ea"`). A checkpoint's first field and its file name carry the mnemonic
  (`checkpoint-ea-<iteration>-...`), so checkpoints written before this change do not load. The check whether a
  checkpoint fits an algorithm (formerly the public `cp_personality_fits()`) is internal: GOptimizer
  makes it before it loads a checkpoint.

## 7. Renames and small API removals

- **Names that said something wrong about their value have a new one** (since 2.0.0-beta1). A
  configuration file that holds an old key is refused with the new name; an old command-line option
  is unknown; a checkpoint of 2.0.0-beta1 does not load. *Migration*: rename the key, the option or
  the member; the values keep their meaning. Getters, setters and members are called as their key.

  | Before | Now | What it is |
  |---|---|---|
  | key, option and member `n_threads` of the websocket, MPI and MQTT consumers; `CONSUMER_LISTENER_THREADS` | `n_server_threads`; `CONSUMER_SERVER_THREADS` | the threads that serve the clients; the consumer `threads` keeps `n_threads`, a client's evaluations are `parallel_evaluations` |
  | key `min_returned_share` of the block `submission` | `min_evaluated_share` | an item that came back with an error does not count |
  | key and option `mqtt_topic`, members `GMqttConsumerConfig::topic`, `GMqttOptions::topic` | `mqtt_topic_prefix`, `topic_prefix` | every topic of a run begins with it |
  | key and member `steepness` of an individual's settings | `sigmoid_scale` | the raw fitness at which half of `barrier` is reached; the larger, the flatter the curve |
  | `GGenome::validityLevel()`, `setValidityLevel()` | `invalidity()`, `setInvalidity()` | above 1 the individual is invalid; the larger, the further from valid |
  | key and member `recombination_method` of the algorithms with parents; the type `DuplicationScheme`, its value `BY_FITNESS`; the option `r_scheme` of the examples GMPIConsumer and GDirectEA | `parent_choice`; `ParentChoice`, `BY_RANK`; `parent_choice` | how the parent of a copied child is chosen; without influence on a cross-over |
  | key and member `adapt_adaption_probability` of an adaptor, `adapt_ad_prob` of the kernels | `adaption_probability_rate`, `ad_prob_rate` | the self-adaption rate of `adaption_probability`, no probability itself |
  | key and member `adaption_threshold` of an adaptor; `DEFAULT_ADAPTION_THRESHOLD` | `sigma_adaption_interval`; `DEFAULT_SIGMA_ADAPTION_INTERVAL` | sigma adapts itself at every that many changed values |
  | key and member `velocity_range_percentage` of `swarm` | `velocity_range_fraction` | 0.15 is 15 % of a parameter's range |
  | key and member `n_informants` of `spso2011` | `n_informed` | the particles each particle informs; the number of its informants is random |
  | key and member `reannealing_steps` of `gsa` | `reannealing_threshold` | the steps without improvement after which a chain's cooling clock restarts |
  | key and member `restart_threshold` of `nm` (since 2.0.0-beta3) | `rebuild_threshold` | the stalls after which the simplices are rebuilt around their best vertices; a restart is a new attempt (`max_restarts`) |
  | keys and members `step_size`, `gradient_method` of `cgd`; the type `GradientMethod` | `first_step`, `direction_rule`; `DirectionRule` | the first step of a descent; the rule of the search direction (the gradient itself: `central_differences`); `finite_step` keeps its name |
  | `GParameterScan::nScansPerformed()` | `nPointsEvaluated()` | counts the points in every mode; it was 0 but for a scan `s(N)` |
  | key and member `finite_step` of `errors` | `first_step` | the first step of the second differences; each parameter's step is then adapted |
  | `minos_low`, `minos_high` in `GHesseErrorResult` and in `errors.json` | `minos_error_low`, `minos_error_high` | the positive distances from the value to the ends of the interval, not the ends |
  | key and member `n_runs_per_optimization` of the meta-optimization, in process and by programs | `n_runs_per_candidate` | the optimizations made for one candidate |
  | key and member `sub_run_start_time` of the program mode | `sub_run_startup_allowance` | the seconds a run may take beyond the share of its budget |
  | keys and members `min_size`, `max_size`, `start_size` of the example cuda-worker (`GImageIndividual.json`) | `min_radius`, `max_radius`, `start_radius` | the radius of a triangle's circumcircle, as before |
  | the constructor parameter and archive tag `diameter` of `GSphereConstraint` | `radius` | the distance from the origin it always limited |
  | the environment variable `GEM_CONFIG_BASENAME`, its constant `CONFIG_BASENAME_ENV` | `GEM_CONFIG_BASE_DIR`, `CONFIG_BASE_DIR_ENV` | the directory below which the configuration files are placed; a program refuses to start while the old name is set |
  | `transformationPolicy` in `GGenome::toJSON()` | `eval_policy` | the name of the setting it holds |

- **The API is frozen for 2.0** (stage 2 of the API freeze, 2026-12-07). The names that the lists in
  `docs/api-surface/` record -- public classes and members, configuration keys and their values,
  command-line options, algorithm mnemonics, the build interface -- are a contract from here on: the
  renames and removals of this section are the last before 2.0 (CODING-STYLE 4.4), but for
  `restart_threshold` of `nm` in 2.0.0-beta3.
- **Small API changes of courtier and common** (source-breaking where a program used them):
  `Gem::Courtier::WaitEnd` is `Gem::Common::WaitEnd` (`common/GWaitEnd.hpp`, with `cause()` and the
  sampler `GWaitEndSampler`); `GBaseConsumerT::nextLineInterval()` is gone (the intervals come from
  `GBackoff`, `lineIntervals_()`); `isFrameKind()` is gone, as is `Gem::Common::Detail::enumFromNumber`,
  now `Gem::Common::enumFromNumber()`; `GWireBlobRegistry::peerHasBlob()` and `markPeerHasBlob()` are
  `peerHas()` and `markPeerHas()` of its base; `GSubmissionPolicy::overdue_after` is a
  `GHmsDuration`. New: `GSubmissionPolicy::checkWaitsForAll()`, `Gem::Common::moduleFile()`,
  `courtier/transport/GIoThreads.hpp`, `startPolled()` of the MPI polled calls, `closeByte()` /
  `closeFromByte()` (an unknown close byte says `ERROR` on every transport).
  The client settings of the networked consumers' structs (`client_prefetch_depth`,
  `client_parallel_evaluations`, `client_first_contact_limit`, `client_end_grace`) stand in their
  common base `PeerClientConfig`: a designated initializer cannot name them, a program sets them
  after the struct is made (`config.client_prefetch_depth = 2;`). The MPI consumer's `n_server_threads` is a
  `std::size_t` as the others'. `GWebsocketConsumerProviderT` and `GMqttConsumerProviderT` are
  aliases of `GPeerConsumerProviderT`.
- **Simulated annealing (`GSimulatedAnnealing`, mnemonic `sa`) is gone** (source- and
  configuration-breaking): its class, settings, `GSimulatedAnnealing.json` and the example `direct-sa`
  are removed. Classical simulated annealing is a configuration of the generalized simulated
  annealing: `gsa` with `qv = 1`, `qa = 1`, `cooling = GEOMETRIC` (the factor `alpha`, 0.95 by default)
  and `max_stall_iterations = 0`, so that the iteration limit ends the run; the example
  `07-without-goptimizer/direct-gsa` sets it up in code. The evolutionary algorithm has the replacement
  mode `METROPOLIS_SINGLE` (keys `metropolis_temperature` and `metropolis_cooling`): the i-th best child
  replaces the i-th parent if it is at least as good, otherwise with the Metropolis probability. It is
  not the old algorithm: the EA's step-size control, sigma recombination and success measurement act
  in it as in every mode.
- **`GParChild` is `GParentChildAlgorithm`** (source-breaking): the public base of the algorithms with
  parents and children, `geneva/oa/GParentChildAlgorithm.hpp`, and its settings `GParChildSettings`
  are `GParentChildSettings`; the personality traits of its individuals, `GBaseParChildPersonalityTraits`,
  are `GParentChildPersonalityTraits` (`geneva/oa/GParentChildPersonalityTraits.hpp`, also the name in
  checkpoints). A program's own algorithm derives as
  `GOptimizationAlgorithmT<GMyAlgorithm, GParentChildAlgorithm>`; the example
  `03-controlling-runs/parent-child-algorithm` shows one.
- **The genome builder's add calls say what their numbers are.** `addDouble(2, -5., 5.)` compiled
  and was one parameter with the value 2; a reader of `addDoublePlainGroup(8, -1., 1.)` could not
  see that -1 and 1 were no bounds. One template, `add<T>`, adds every type: `add<T>(n, spec)` adds
  n parameters of type T (`double`, `float` or `std::int32_t`) in one adaption group, `add<T>(spec)` adds one, and `add<bool>(n)` and
  `add<bool>()` add bools, which take no range. The range is a named value:
  `Genome::Bounds{lower, upper}` or `Genome::Unbounded{.init_range = {lo, hi}}`. The 24 older
  forms are gone (source-breaking); a program replaces each call by its line of this table, in
  which `B{a, b}` stands for `Genome::Bounds{a, b}` and `U{a, b}` for
  `Genome::Unbounded{.init_range = {a, b}}`:

  | old call | new call |
  |---|---|
  | `addDouble(init, min, max)` | `add<double>(B{min, max}).init(init)` |
  | `addDouble(init)` | `add<double>(U{0., 1.}).init(init)` |
  | `addDoubleGroup(n, min, max)` | `add<double>(n, B{min, max})` |
  | `addDoubleArray(n, min, max)` | `add<double>(n, B{min, max}).separateGroups()` |
  | `addDoublePlainGroup(n, lo, hi)` | `add<double>(n, U{lo, hi})` |
  | `addDoublePlainArray(n, lo, hi)` | `add<double>(n, U{lo, hi}).separateGroups()` |
  | `addDoubleGroup(starts, min, max)` | `add<double>(starts.size(), B{min, max}).init(starts)` |
  | `addDoublePlainGroup(starts, lo, hi)` | `add<double>(starts.size(), U{lo, hi}).init(starts)` |
  | `addDoubleRandom(min, max)` | `add<double>(B{min, max})` |
  | `addDoublePlainRandom(lo, hi)` | `add<double>(U{lo, hi})` |
  | `addFloat...`, `addInt32...` | as for double, with `add<float>` / `add<std::int32_t>` |
  | `addBool(init)` | `add<bool>().init(init)` |
  | `addBoolGroup(n)` | `add<bool>(n)` |
  | `addBoolArray(n)` | `add<bool>(n).separateGroups()` |

  The layout these calls build, and with it what is serialized, is the same as before. What a
  program meets beyond the new spelling:
  - the numbers of a range have the type of the parameter: `Genome::Bounds{-5.f, 5.f}` for a
    float, `Genome::Bounds{0, 9}` for an int32 (both ends are values it takes). Numbers of
    another type, a range for a bool, a floating-point count and numbers without `Genome::Bounds`
    or `Genome::Unbounded` around them do not compile;
  - float and int32 have the forms only double had: groups without bounds, a vector of start
    values (`.init(std::vector)`);
  - a count of 0 and a range with `lower > upper` end the add call with a `gem_exception` (an
    inverted range of doubles was refused later, by `setGenome()`; equal ends stay a parameter
    fixed at that value), and so does a floating-point range whose width or whose sum of the ends
    exceeds the largest value of the type, such as `B{1e308, 1.7e308}`;
  - `build()` refuses a parameter without bounds whose start value or init range lies so close to the
    largest number of its type that a step could pass it (from about half that number); the EA,
    Nelder-Mead and the swarm evaluated infinity or NaN there. It also refuses an init range so narrow
    that the start in units of its width passes that number;
  - `.separateGroups()` is called before further parameters of the same type are added;
  - `.initRange(lo, hi)` is for bounded parameters and lies inside their bounds. On a parameter
    without bounds it is refused: `add<double>(x).initRange(lo, hi)` is written
    `add<double>(Genome::Unbounded{.init_range = {lo, hi}}).init(x)`.

- **The libraries below geneva and the collection's build say `gem`, not `geneva`.** Their names
  are collection-neutral: inside a name `geneva` became `gem`, `Geneva` became `Gem`, `GENEVA`
  became `GEM`; nothing else changed. What a user changes:
  - the CMake options and compile switches passed with `-D`: `GEM_BUILD_TESTS`, `GEM_BUILD_EXAMPLES`, `GEM_BUILD_BENCHMARKS`,
    `GEM_BUILD_WITH_MPI_CONSUMER`, `GEM_BUILD_WITH_CUDA_BACKEND`, `GEM_USE_CUDA_RNG`,
    `GEM_SKIP_CUDA`, `GEM_FORCE_CUDA`, `GEM_MIN_CUDA_VERSION`, `GEM_SANITIZER`,
    `GEM_BUILD_WITH_COVERAGE` (each was `GENEVA_...`). The keys of `genevaConfig.gcfg` are
    unchanged; a build directory configured with the old names is configured again
    (`build.sh <gcfg> --clean -y`). The six tuning switches `GENEVA_COMMON_DEFAULT_BUFFER_SIZE`,
    `GENEVA_HAP_RANDOM_FACTORY_DEFAULT_ARRAY_SIZE`, `..._DEFAULT_BUFFER_SIZE`, `..._DEFAULT_GET_WAIT`,
    `..._SEED_VECTOR_SIZE` and `GENEVA_HAP_FACTORY_QUEUE_PREALLOCATED` are gone: they changed the
    layout of installed classes inside Geneva's own build only. Their values are fixed constants
    in `hap/GHapEnums.hpp` and `common/GCommonEnums.hpp`;
  - the environment variables `GEM_CONFIG_BASE_DIR` and `GEM_RUN_TIMEOUT` (`startLocalJobs.sh`);
  - the log files a program writes into its working directory: `GEM-EXCEPTION.log`,
    `GEM-TERMINATION.log`;
  - the file `GEM_COMMIT` at the top of the sources and the container build argument
    `GEM_COMMIT` (`--build-arg GEM_COMMIT=$(git rev-parse HEAD)`);
  - the CMake presets `gem-default` (`CMakePresets.json`) and `gem-from-script` (written by
    `build.sh`);
  - the functions of the installed CMake package `GEM_STAMP_PROGRAM()` and
    `GEM_MATERIALIZE_CONFIGS()`;
  - in C++: `gem_exception`, the module manifest (`GemModuleManifest`, `GemContribution`,
    `GemCompat`, `GEM_MODULE_ABI_STAMP`, `GEM_MODULE_ABI_VERSION`, `GEM_BUILD_FINGERPRINT`), the exported entry point `gem_module_manifest()` (a module built
    before the rename is not found and is rebuilt), the version macros `GEM_VERSION`,
    `GEM_VERSION_MAJOR` / `_MINOR` / `_PATCH` / `_PRERELEASE` / `_STRING`, and
    `Gem::Common::gemCommit()` in `common/GGemCommit.hpp`.

  What stays: the package (`find_package(Geneva)`, the `Geneva::` targets and every result
  variable of the package, `GENEVA_VERSION` included), `GENEVA_ADD_INDIVIDUAL_MODULE()` and
  `GENEVA_DECLARE_MODULE()`, install paths, image and package names, `genevaConfig.gcfg`
  and its keys, the keys of configuration files and the command-line options of programs, and
  everything of the geneva library (`Gem::Geneva`).

- **geneva's short namespace names are `OA`, `Genome`, `Individuals` and `Benchmarks`, inside
  `Gem::Geneva`** (were the global aliases `oa`, `gen`, `gind` and `gbm`, then `OA`, `Genome`,
  `Individuals` and `Benchmarks` in the global namespace): `Gem::Geneva::OA` is an alias of
  `Gem::Geneva::OptimizationAlgorithms` (`geneva/GNamespaceAliases.hpp`), the other three are the
  namespaces themselves. A program writes `using namespace Gem::Geneva;` (or aliases of its own)
  and then `OA::GEvolutionaryAlgorithm`, `Genome::GGenomeBuilder`; Geneva declares nothing in the
  global namespace, so a program may have a `Genome` or `Benchmarks` of its own there. The store
  of the algorithms' factories, `oaFactoryStore()` and `GOAStore`, is `Gem::Geneva::` as well.
  The archive of `GMetaOptimizerIndividualT` tags its genome base `GGenome` (was `gen::GGenome`),
  as every other class tags a base by its bare name; a checkpoint written before does not load.

- **A parameter-scan or profile specification carries no label.** A variable is addressed by
  its index in the value channel of its type (`d(0, -1., 1., 10)`); a trailing label such as
  `d(0, -1., 1., 10, x)` is refused when the specification is parsed, with a message that names
  it (a progress plot names its variables with `setVariableNames()`). With the label the
  remainder of the by-name addressing left: `ScanSpec<T>::index` replaces the
  `(mode, name, index)` tuple `var` (and the `NAMEANDIDTYPE` alias) and `getVarAddress()`.

- **The genome-only marker is `static constexpr bool genome_only = true;`** (was
  `using gemfony_flat_individual = void;`, then `using genome_only = void;`, which stays valid
  during the beta). A leaf individual whose state is its genome declares it to opt into the
  generated empty member list; the meaning is unchanged.

- **The best-individual accessors hand out sole ownership** (source-breaking; the return type
  changed, the semantics did not — these accessors always returned a fresh clone). On every
  optimization algorithm and on `GOptimizer`:

  | before | after |
  |---|---|
  | `std::shared_ptr<T> getBestGlobalIndividual<T>() const` | `std::unique_ptr<T> getBestGlobalIndividual<T>() const` |
  | `std::vector<std::shared_ptr<T>> getBestGlobalIndividuals<T>() const` | `std::vector<std::unique_ptr<T>> getBestGlobalIndividuals<T>() const` |
  | `std::shared_ptr<T> getBestIterationIndividual<T>() const` | `std::unique_ptr<T> getBestIterationIndividual<T>() const` |
  | `std::vector<std::shared_ptr<T>> getBestIterationIndividuals<T>() const` | `std::vector<std::unique_ptr<T>> getBestIterationIndividuals<T>() const` |

  Code that binds the result with `auto` needs no change; code that spells the type replaces it
  with `auto` (or with the `unique_ptr` spelling). A caller that genuinely wants shared ownership
  converts at its own site — `unique_ptr` converts to `shared_ptr` implicitly. Storing the result
  in a container of `shared_ptr` needs a `std::move`. Two follow-on signatures moved with them: the
  smart-pointer `operator<<` overloads of the example/library individuals take a
  `const std::unique_ptr<T>&`, and `GExternalEvaluatorIndividual::archive()` takes a
  `std::vector<std::unique_ptr<GExternalEvaluatorIndividual>>`.
- **`GGenome::personalityTraits()` returns a reference** (source-breaking): the typed form
  `personalityTraits<T>()` returns `T &` and the untyped form `GPersonalityTraits &`, each with a
  const overload; they returned a `std::shared_ptr` by value, which every call copied (an atomic
  count, e.g. in each comparison of a sort). The traits stay owned by the individual: the reference
  is valid until the personality is replaced or reset or the individual is destroyed. *Migration*:
  `->` after the call becomes `.`; a variable bound with `auto` becomes `auto &`; a check for an
  empty pointer goes, as the call throws when no personality is set.
- **The archives of the bests can be read without copies** (new): every optimization algorithm
  offers `visitBestGlobalIndividuals(visitor)` and `visitBestIterationIndividuals(visitor)`, which
  call the visitor with each entry as a `const GGenome &`, best first, in the order of the copies
  `getBest...Individuals()` return; a visitor that returns `bool` ends the visit with `false`. The
  entries are the archive's own individuals and carry the algorithm's scratch (personality,
  adaption state), which the copies do not. The library's monitors read the bests this way; the
  copying accessors stay for a caller that keeps individuals.
- **`GOptimizer::getBestGlobalIndividual(s)()` return the bests of the whole run** (behaviour change):
  they could return the best of the last algorithm's last population, which with comma selection,
  annealing or a swarm need not hold the best found. They now read the archive of best individuals
  of the chain's last algorithm, into which the bests of the algorithms before it went.
  `GOptimizer::getBestIterationIndividual(s)()`, which threw, return the best of the last iteration of
  the chain's last algorithm.
- **`GOptimizer` is no container of individuals** (source-breaking): it no longer derives from
  `Gem::Common::GPtrContainerT<GGenome>`. It holds the individuals of a run in a private member: the
  seeds (`push_back()`), the hand-over between the algorithms of a chain, the last algorithm's
  individuals after the run. Of the container's calls `push_back(seed)` (a null pointer is refused),
  `size()`, `empty()` and `clear()` remain. After a run `go[0]` or an iteration over `go` looked like
  a result but was the last algorithm's individuals, not the bests of the run; *migration*: read the
  results with `getBestGlobalIndividual(s)()` (or another `getBest...()` call).
- **An algorithm of a chain hands on the content of its archive of best individuals, and nothing
  else** (behaviour change, source-breaking). The key `copy_best_individuals_only` of
  `GOptimizer.json`, `GOptimizer::setCopyBestIndividualsOnly()` / `copyBestIndividualsOnly()` (the
  getter was `onlyBestIndividualsAreCopied()` up to 1.9) and
  `GOptimizationDescription::copyBestIndividualsOnly()` are gone, and with them the hand-over of a
  whole population; an algorithm that ended early handed on its population, too, and now its
  archive. *Migration*: remove the key (a file that has it is refused, as with every unknown key)
  and the calls; how many individuals go on is set by `n_record_best_individuals`. In detail:
  - at the end of a run, also one that ended early or was halted within an iteration, the evaluated
    individuals of the last population are offered to the archive once more. The evolutionary
    algorithm so hands on children as well where the archive has places for them; in the Pareto
    modes only individuals that nothing dominates enter;
  - an algorithm that ended early, or that a halt criterion ended within an iteration, before it
    evaluated anything itself hands nothing on: the next one starts from the individuals this one
    was given. Unless a stop request was the halt, a warning and the final report name the
    algorithm, its position in the chain, the reason and what the chain goes on with, and
    `earlyEnds()` holds it;
  - `prepareForHandOver(GGenome &)` (new) brings an individual into the form in which it leaves an
    algorithm: without scratch and without the veto on its
    post-processor, which used to stay on what a run handed out.
- **Individuals may share one pre- or post-processor:** the copy of an individual into another wrote to the
  processor that others held as well. With one processor registered with several start individuals the
  evolutionary algorithm did so from several threads, which could end a run with a crash.
- **A run leaves its population in one form** (behaviour change): every optimization algorithm ends
  a run with its population ordered by fitness and without its own roles, and a new run takes the
  individuals it is given in that form; the base class does both, not each algorithm. What a run
  leaves: no individual carries the algorithm's scratch (personality, data blocks) or a submission role;
  the evaluated individuals stand first, with one criterion best first (ties in their order), with
  several in non-domination fronts by rank, within a front by hypervolume contribution, largest first,
  the best in the main criterion first of all (`orderForHandOver()` in `GPopulationTools.hpp`); the
  unevaluated stand behind. What a run receives: individuals in that order -- a set another run handed
  over has it, a user's own individuals are brought into it -- so Nelder-Mead builds its simplices, the
  conjugate gradient descent its starting points around the best, and an algorithm that needs fewer
  individuals than it is given keeps the first ones (with several criteria a spread front). An
  individual that carries an algorithm's scratch is refused with a message naming the algorithm and
  the position; so is an empty population, in one message for every algorithm. The copies of the bests
  carry no scratch either. Before, five of eleven algorithms kept their best at slot 0 by means of
  their own. A run resumed from a checkpoint goes on with the state the checkpoint holds.
- **An algorithm reports the fitness of its iteration's best individual** (behaviour change): ant colony
  optimization, the conjugate gradient descent, generalized simulated annealing, Nelder-Mead, the
  parameter scan, SPSO-2011, sep-CMA-ES and the swarm report through `bestFitness()` (`GPopulationTools.hpp`).
  When no individual was better than the worst case (every one invalid, say), they reported the
  worst case as raw and transformed fitness; they report the best individual's own fitness now, so a
  monitor that prints the raw best shows a real value. Ties go to the first individual, a NaN fitness
  counts as worst. The sorts of the population that remain in the evolutionary algorithm, simulated
  annealing and sep-CMA-ES are stable: tied individuals keep their order, and of a tied parent and child
  in (mu+nu) selection the child survives.
- **The EA's iteration accessors describe the last iteration** (behaviour change): in the
  single-criterion sorting modes `getBestIterationIndividual(s)()` returned the best of all
  iterations so far, as the global accessors do; the iteration archive is now replaced in every
  iteration, as in the other algorithms and the Pareto modes.
- **The EA's global archive in the Pareto modes keeps the run's non-dominated individuals**
  (behaviour change): it was replaced by the current front in every iteration, which dropped the
  bests a chain handed over and, under comma selection, earlier trade-offs. Each front is now merged
  in and only what is dominated drops out (`GFixedSizePriorityQueueT::eraseIf()` is new).
- **Pareto dominance counts a tie on a criterion as neutral** (behaviour change, a defect):
  `paretoDominates()` took equal values for "worse", so (1, 2) did not dominate (1, 3). The current
  front, the NSGA-II ranking of the EA and sep-CMA-ES and the EA's archive kept such individuals.
- **Ties count for the newer candidate and for reaching a limit** (behaviour change): the quality
  threshold ends a run when the best fitness equals it (it had to be better, so a threshold set to a
  known optimum was never reached); the one-fifth rule counts a child as good as its parent as a
  success (the (1+1)-ES rule f(child) <= f(parent); sigma no longer shrinks on a plateau); in
  `MU_COMMA_NU_KEEP_BEST_SINGLE` a child as good as the best parent replaces it, as in `MU_PLUS_NU_SINGLE`;
  the stall action (`stall_counter_threshold`) fires when the counter reaches the setting, as
  `max_stall_iterations` does (it fired one iteration later).
- **Nelder-Mead breaks ties by the age of a vertex; the NSGA-II order within a front is stable**
  (behaviour change): of vertices of equal fitness the one that took its point later ranks worse, so
  the newest of tied worst vertices is reflected next and an old best stays the best (Lagarias et al.
  1998); the lower index decided before. The crowding distance and the order by it keep members of
  equal value in their order, so the ranking no longer depends on the library's sort.
- **Nelder-Mead leaves a start half an edge from a bound** (behaviour change): the step to such a
  vertex was reflected onto the start, so that with the default `initial_edge` of 0.1 a parameter that
  started at 95 % of its range kept its value for the whole run. The vertex now lies on the other side.
  The same holds for a restart, and for a parameter without bounds whose start is so large that adding
  the edge changes nothing.
- **The steps of the conjugate gradient descent no longer depend on the scale of the function value**
  (behaviour change): a run on `s * f` or with another unit of a parameter and its range takes the same
  path. `first_step` is what its description says, the largest change of a parameter in the first step in per
  mill of its range (it was multiplied with the gradient, so that a function with values around 0.03 hardly
  moved); later line searches start from the length that promises the change of the step before, L-BFGS
  from length 1. After a search without a step
  the descent begins anew with steepest descent and that first step. L-BFGS keeps its history of up to
  `lbfgs_memory` pairs (it dropped it every n-th iteration, n the number of parameters). `GLineSearch` takes the lowest
  trial that satisfies the Armijo condition instead of the longest, goes on with longer lengths while the
  longest is the best, and evaluates one trial more at the minimum of a parabola; in `GLineSearchOptions`,
  `alpha_init` is the expected length (it was the largest), `backtrack` is 0.25 (0.5) and `alpha_max`
  is new. On 13 quadratic and Rosenbrock functions of 2 to 30 parameters, Polak-Ribiere+ comes within
  1 % of the range of the minimum after a median of 25 to 2576 evaluations; before, it did not arrive
  within 200 (n + 5) evaluations on 7 of them. *Migration*: a first step that made up for the scale
  of a function can go back to the default.
- **`cgd` builds its search direction with L-BFGS by default** (behaviour change): `direction_rule` is
  `LBFGS` (Liu and Nocedal 1989), it was `CONJUGATE_PR_PLUS`. Measured on test functions with 2 to 40
  parameters, it comes closer to the minimum with the same number of evaluations, also with noise, with
  kinks and for float parameters; the class comment says where a conjugate rule is ahead. The
  difference-quotient children no longer carry a copy of the descent's memory, which with 2000
  parameters took 840 MB with L-BFGS and takes 109 MB now, and a run resumed with another
  `lbfgs_memory` begins its history anew; it wrote behind the end of the old one. *Migration:*
  `"direction_rule": { "value": "CONJUGATE_PR_PLUS" }` gives the former rule.
- **The conjugate gradient descent treats bounds as bounds** (behaviour change): a trial step stops at the
  bound of a parameter (it was folded back into the range, to an unrelated point); a parameter that is
  at its bound and would descend out of its range is held for the iteration, so that it does not dictate
  the steps of the others (projected gradient, after Bertsekas 1982); a difference quotient near a
  bound is taken inside the range (a folded probe gave it the wrong size or sign). A probe in an invalid
  region (worst case or infinite value) holds its parameter as well; it ended `optimize()` with an
  exception. A parameter without bounds is not limited to one width of its start range per step. A run
  that stays inside its bounds is unchanged. The limits of a parameter in the normalized coordinate
  come from the new `internalFpLimits()` (`geneva/GenevaHelperFunctions.hpp`), for the error estimation too.
- **The conjugate gradient descent reports the best point it evaluated** (behaviour change): the trials of
  its line searches and its difference quotients count, not only the starting points. The archive of the
  best individuals, `bestGlobalFitness()`, the stall counter and `quality_threshold` see them, and the
  archive also those of an iteration that breaks off. On a function with noise the starting point need not
  reach the value of the trial it moves to, and that trial was lost. The path of the descent is unchanged; a
  run that ends by `max_stall_iterations` or `quality_threshold` may end in another iteration.
- **After a run that ended within an iteration, `bestGlobalFitness()` is that of the archive's best**
  (behaviour change): what the iteration had evaluated when it ended early or was halted joined the
  archive of the best individuals already, but the best known fitness stayed that of the last complete
  iteration. A run whose iterations are complete is unchanged.
- **Nelder-Mead counts a trial in the iteration it is evaluated in** (behaviour change): the best fitness
  of an iteration is that of everything evaluated in it, not of the vertices only, which a trial joins an
  iteration later or never. `quality_threshold` ends a run up to several iterations earlier, and one that
  ends by `max_stall_iterations` may end earlier or later. The moves of the simplices are unchanged
  without rebuilds (`rebuild_threshold` 0, the default); with a threshold above 0 the rebuilds come in
  other iterations than before, since they wait for stalled iterations.
- **What the conjugate gradient descent is for**: smooth functions. It can end earlier and at a worse
  point than in 2.0.0-beta1 on others, since it no longer jumps about with steps the size of the gradient:
  with noise in the value `finite_step` must be large enough for the change of the function over a probe to
  exceed the noise (the default is 1e-5 of the range); at kinks
  (absolute values, maxima) use Nelder-Mead (`nm`); a constraint that ties several parameters together
  stops the descent where it meets it. Steepest descent stays slow on badly conditioned functions.
- **SPSO 2011 follows its specification in two rules** (behaviour change): the first velocity is drawn
  from U(min - x, max - x) (Clerc, equation 3.4; it was SPSO 2006's half-diff rule) and the trial point
  lies at the uniform radius U(0, r) of the specification's default (it was U(0,1)^(1/n) r, which
  stopped the swarm from contracting in high dimension: 100-dimensional sphere, 1000 iterations,
  median 197 before, 3e-7 now).
- **One choice of a parent in `GParentChildAlgorithm`** (source-breaking for derived classes): the
  protected `randomRecombine()` and `valueRecombine()` are removed; the serial and the parallel recombination
  draw every child's parent through the one private choice by the recombination scheme.
- **The swarm converges to an optimum on a bound** (since 2.0.0-beta2; behaviour change of `swarm`): where a position
  beyond a bound is folded back into the range, the velocity along this parameter becomes 0 (S. Helwig, dissertation,
  Erlangen 2010). It was kept before, and the particles left the range again and again.
- **The swarm no longer copies every particle in every iteration** (behaviour change): a particle whose
  evaluation was lost goes to its personal best instead of its position in the last iteration. The
  flag `no_position_update_` of `GSwarmAlgorithmPersonalityTraits` and its functions are gone.
- **The base stamps every individual's position before the monitors run** (behaviour change,
  source-breaking): `GOptimizationAlgorithmBase` stamps the population position when the
  personalities are set and after every iteration, so a monitor reads each individual's slot (after
  the selection of the evolutionary algorithm it read the slot before it);
  the algorithms stamp nothing themselves and `markIndividualPositions()` is private. The swarm's
  traits derive from `GPositionPersonalityTraits`, as a user's traits class must. Removed, as
  written but never read: sep-CMA-ES's `setRank()` / `getRank()`, the `GParetoTag` mixin of the
  EA's and sep-CMA-ES's traits (`isOnParetoFront()`, `setIsNotOnParetoFront()`,
  `resetParetoTag()`), and the parent counter of `GParentChildPersonalityTraits`
  (`getParentCounter()`; `isParent()` stays). Checkpoints written before this change do not load.
- **New algorithm `cmaes`** (since 2.0.0-beta2): `GCmaEvolutionStrategy`, the CMA evolution strategy with the
  full covariance matrix after N. Hansen, "The CMA Evolution Strategy: A Tutorial" (arXiv:1604.00772v2), with the
  treatment of bounds of R. Biedrzycki, Swarm and Evolutionary Computation 52, 100627, 2020 (a sample beyond a
  bound is drawn anew, at most `max_redraws` times, 100 by default), and where no draw lies inside that of Hansen
  et al., IEEE TEC 13(1):180-197, 2009 (a penalty). With `max_redraws` 0 the penalty alone treats the bounds, which
  needs far fewer evaluations for an optimum in a corner of the range.
  *Which of the two:* `cmaes` where the parameters depend on each other, up to 200 of them; it needs in the
  order of n^2 evaluations to learn their dependencies. `sepcma` where they do not, or for more. In a narrow
  valley askew to the parameters only `cmaes` gets on; early in a run, or with a few dozen iterations in all,
  `sepcma` is often ahead.
  *Settings:* `lambda` (0: 4 + floor(3 ln n); where evaluations run in parallel, at least as many as can run at
  once), `initial_sigma`, `max_redraws`, and those of every algorithm. `max_iterations` and `max_stall_iterations` are 0 by
  default: the search learns for long without a better value, needs more
  iterations the more parameters there are, and ends by itself; `lastHalt()` says why. With expensive
  evaluations set `max_evaluations` or `max_duration`.
  *`sepcma` ends by itself as well* (behaviour change): `max_iterations` and `max_stall_iterations` are 0 by default,
  not 1000 and 20. From a start near the optimum the limit of 20 ended every run with 40 or more parameters after
  21 iterations with the start value as its result. The run ends when the search has converged (`tol_x`), when its
  best values stay the same (`equal_fun_values`) or when they improve no more (`stagnation`): on simple
  functions after the evaluations it needs to converge, on a difficult one as long as it finds better values. A
  configuration file that names the two keys keeps its limits; where evaluations are expensive, set
  `max_evaluations` or `max_duration`.
  `cmaes` and `sepcma` share the new base class `GSearchDistributionAlgorithm`. *Migration for `sepcma`:* none for
  programs and configuration files, whose keys keep their names (`mu` and `use_diagonal_cma` are written behind
  `submission` now); a checkpoint written before does not load.
- **Restarts at a standstill** (since 2.0.0-beta3): an algorithm can begin a new attempt from a random start
  inside the initialization ranges when a halt of the kind STANDSTILL would end it. Every algorithm that searches
  does so, one of your own without code for it; only `ps` and `errors`, which work off a plan, and the meta-EA
  refuse it.
  *Settings,* a group `restarts` in the algorithm's file: `max_restarts` (0: none, the default), and for `cmaes`,
  `sepcma`, `ea` and `swarm` `population_growth` (2: each attempt has twice the population of the one before, up to
  1024 times the first; 1: it stays), after A. Auger and N. Hansen, "A Restart CMA Evolution Strategy With
  Increasing Population Size", CEC 2005. The parents of `ea` grow in proportion, `swarm` gets more neighborhoods.
  The others restart at the same size: a larger population did not help them in our measurements (`spso2011`, `acor`)
  or consists of independent searches (`cgd`, `nm`, `gsa`).
  *Limits:* all attempts share the limits of the algorithm and of the run, and one whose first iteration does not fit
  is not begun; after a limit, a reached quality, a stop or a criterion with the action END_RUN there is none. The
  best of all attempts is the result, in the Pareto modes of `ea` the front of all; a standstill there is one of the
  first criterion, unless the program registers a criterion of this kind. A halt of `anyOf()` is of the kind of the
  first reached part that states no standstill, so that a limit in it ends the run. A run whose restarts can never
  happen, since no criterion of the kind STANDSTILL is on, begins with a warning.
  *Reading it:* `attempts()` of an algorithm returns for each attempt its halt, iterations, evaluations,
  population size and best (`Attempt`, `geneva/oa/GHalt.hpp`); a halt criterion sees the running one in
  `HaltContext::attempt`. `stallCounter()` counts within the attempt, `iteration()` and `nEvaluations()` through all.
  A criterion of the kind STANDSTILL is set back for each attempt by its `startRun_()`, any other goes on
  counting; `startAttempt_()` changes that.
  *Checkpoints* hold the attempts: a resumed run goes on with the one it was written in, its stall counter and its
  size, and `max_restarts` is that of the new job. One written before does not load.
  *For algorithms of your own:* an attempt begins with one individual, the new start. `adjustPopulation_()` brings the
  population to its size, `initRunState_()` builds what a run starts with, and `init()` runs again, without a
  `finalize()` between the attempts. An algorithm whose first iteration evaluates more than the others overrides
  `attemptEvaluations_()`, one that cannot begin anew `whyNoRestarts_()`. One whose population grows derives its
  settings from `GGrowingPopulationSettings` and sizes its population by `attemptGrowth_()`; one derived from
  `GParentChildAlgorithm` does so already, if it reads `nParents()` and not the setting.
  *Refused* with a message: restarts together with `population_growth.growth_rate` of `ea`.
  `rebuild_threshold` of `nm` is another thing: it rebuilds the simplices around their best vertices within an
  attempt.
- **A run says why it ended** (since 2.0.0-beta2; source-breaking for algorithms of one's own):
  `GOptimizationAlgorithmBase::lastHalt()`, and `GOptimizer::lastHalt()` for the last algorithm of a chain, return
  a `Halt` (`geneva/oa/GHalt.hpp`): the name of the criterion (`max_duration`), its kind (`HaltKind`: STANDSTILL,
  LIMIT, GOAL_REACHED, STOPPED, WORK_DONE), its action (`HaltAction`: END_ALGORITHM or END_RUN) and `why()`, the text
  of the log. It is not set while a run goes on, after an early end (`earlyEnd()`) and in a checkpoint. A program
  that repeats searches asks for the kind STANDSTILL.
  *Migration:* `customHalt_()` of an algorithm is gone. Its constructor registers a halt criterion of its own with
  `registerOwnHaltCriterion_()`, a class derived from `GHaltCriterionT<Algorithm>` (below): of the kind STANDSTILL if
  the search can get no further, WORK_DONE if nothing is left to do. The type `OnUnresolved`
  is `HaltAction` now; the setting `on_unresolved` and its values stay. In the log the reason stands in the line
  "Terminating optimization run because ..." instead of below it, the texts of the limits
  are new, and the line "custom halt criterion has triggered" is gone.
- **Halt criteria of one's own** (since 2.0.0-beta2): a class derived from `GHaltCriterion` implements `check_()`,
  which sees a `HaltContext` (the algorithm, read only, and the whole run so far) and returns `endAlgorithm()` or
  `endRun()` with the reason, and `clone_()`. `GHaltCriterionT<Algorithm>` is the base of one made for a type of
  algorithm. `registerHaltCriterion()` of an algorithm, or of `GOptimizer` for every algorithm of the chain, takes
  it; `GOptimizer` asks one made for a type of algorithm only where it fits. `endAlgorithm()` hands over to the next
  algorithm, `endRun()` ends the run with its result, also when a limit of the settings is reached in the same
  iteration. `Halt::criterion` tells a program by its type which criterion it was. A checkpoint does not hold the
  criteria; a program that resumes a run registers them again. One object is registered once; a run refuses to
  start otherwise.
  *Ready for use* (`geneva/oa/GHaltCriteria.hpp`): `GIterationCriterion`, `GEvaluationCriterion` and
  `GDurationCriterion`, each for the algorithm or the whole run (`HaltScope`), `GStallCriterion`,
  `GQualityCriterion`, and the combinations `allOf()`, `anyOf()` and `notReached()`. The settings use the same classes;
  0 switches a limit off in both. The criteria by which an algorithm ends itself are public classes as well, for
  combinations: `GTolX`, `GEqualFunValues` and `GStagnation` of `GCmaEvolutionStrategy` and
  `GSepCmaEvolutionStrategy`, `GNoEffectCoord`, `GNoEffectAxis` and `GConditionCov` of the first, and
  `GConjugateGradientDescent::GNoDescent`.
  *Behaviour change:* a stop request ends the chain; before, each later algorithm still started and halted after
  at most one iteration. `GOptimizer::lastHalt()` and the results come from the last algorithm that ran.
  `chainOffset()` of an algorithm is 0 again after the run of its chain. Checkpoints written before do not load.
- **Limits of the whole run** (since 2.0.0-beta2): the keys `max_run_evaluations` and `max_run_duration` of
  `GOptimizer.json`, the options `--max_run_evaluations` and `--max_run_duration`, and `setMaxRunEvaluations()` and
  `setMaxRunDuration()` of `GOptimizer` hold for all algorithms of a chain together; `max_evaluations` and
  `max_duration` limit one algorithm as before. 0, the default, means none. An iteration that could exceed the
  number of evaluations is not begun: its algorithm ends, one behind it that does not fit is passed over, and one that
  needs fewer may still run; once they are used up, the run ends with its result. The time limit ends the run, also
  while it waits for evaluations. `min_iterations` and `min_duration` of the running algorithm come first. A resumed run counts the evaluations before its checkpoint and has the
  whole time again.
- **A warning at the start of a run that nothing ends** (since 2.0.0-beta2): no limit is set, neither for the
  algorithm nor for the whole run, and there is no halt criterion, so that only a stop request ends it.
- **The eigenvalues of a symmetric matrix** are a building block of `common`: `Gem::Common::eigenSystem()`
  (`common/GEigenSystem.hpp`), before private to the parameter-error estimation.
- **sep-CMA-ES forms the step of its mean from the steps of the samples**, no longer from the difference
  of two means, whose rounding a small sigma blew up. Runs that ended with an exception (`val is
  infinite`) go on: long ones with float parameters and without a limit on stalls, and those of
  parameters without bounds that start far from their init range.
- **sep-CMA-ES keeps every coordinate alive in long runs** (behaviour change): a run without a limit on
  stalls could end with an exception (`val is infinite`) after some thousand iterations, when sigma had
  shrunk and a variance grown until it overflowed. sigma and the variances are now scaled after each
  update so that the largest variance is 1, so `sigma()` is the largest standard deviation of a coordinate;
  and no coordinate becomes narrower than the rounding error of its mean. Without `use_diagonal_cma`, where
  all coordinates share one width, neither is done. A sample of a parameter without bounds that lies
  beyond the largest value of its type, whose evaluation failed, is held shortly before that value.
- **`cgd` ends when no starting point can go on** (behaviour change): on a constant function, on a step of a
  piecewise constant one or with every parameter at its bound an iteration evaluates nothing, so neither
  it nor `max_evaluations` ended a run without a limit on iterations or stalls. The run now ends after
  the first such iteration (not before `min_iterations` and `min_duration`) and logs the reason. A starting
  point where a search along the steepest descent from `first_step` on finds no lower value can go on no
  more either; it repeated that search in every iteration until `max_stall_iterations` ended the run. The
  result is the same, with 17 to 75 % fewer evaluations on the sphere, an ellipsoid and the function of
  Rosenbrock with 2 and 10 parameters. An objective with noise could accept a step in such a repetition;
  for it `finite_step` must exceed the noise.
- **The EA and sep-CMA-ES install the general traits** (source-breaking): their traits classes held
  nothing of their own, so `GEvolutionaryAlgorithm_PersonalityTraits` and
  `GSepCmaEvolutionStrategy_PersonalityTraits` (and their headers) are gone. The evolutionary
  algorithm installs `GParentChildPersonalityTraits`, sep-CMA-ES
  `GPositionPersonalityTraits`; code that named the removed classes names these. Checkpoints of the
  two algorithms written before this change do not load.
- **Fitness comparisons have four explicit names** (source-breaking): `Gem::Common::isBetter()` and
  geneva's `isBetter()` / `isWorse()` (all overloads) are removed. Use `isStrictlyBetter()`,
  `isStrictlyWorse()`, `isBetterOrEqual()` or `isWorseOrEqual()`, each for two values under a
  `SortOrder` (common) or a `MaxMode` (geneva), and in geneva also for two individuals by reference
  (their main criterion); `GBestFirst` sorts individuals best first. A tie is neither strictly better
  nor strictly worse (`isWorse()` was "not better", so a tie counted as worse); NaN is worse than every
  number and equal to NaN. The protected `isBetter()` overloads of `GFixedSizePriorityQueueT` are
  removed as well.
- **The EA's Pareto archive is trimmed by hypervolume contribution** (behaviour change): beyond
  `n_record_best_individuals` it kept the best by the first criterion, so it held one end of the front.
  Now the member with the smallest exclusive share of the hypervolume goes, one at a time (as the
  selection of SMS-EMOA), so the ends of the front stay and the rest spreads along it; exact for any
  number of criteria (the WFG algorithm from four on), whatever their units; with two criteria a
  trade-off far from the others does not blur their shares. `n_record_best_individuals = 0` is no longer
  refused and means no limit. New tools: `GParetoBenchmarkIndividual` (ZDT1, ZDT2, DTLZ2 with any
  number of criteria), `hypervolume()`, `crowdingDistances()` and `trimByHypervolume()` in
  `GParetoTools.hpp`.
- **`n_record_best_individuals` sets the capacity of both archives** (behaviour change): the
  iteration archive kept 10 whatever the key said, and a run resumed from a checkpoint had 10 as
  well. In code it is `settings().n_record_best_individuals`.
- **The archives of best individuals hold each candidate once** (behaviour change):
  `GGenomeFixedSizePriorityQueue` treats individuals with equal parameter values and equal fitness as one entry.
  Under plus selection a surviving parent was recorded again in every iteration, so
  `getBestGlobalIndividuals()` could return the same individual several times (and GOptimizer's merge of a
  chain's archives, too). `GFixedSizePriorityQueueT` has a hook `isSameEntry()` for this, by default
  the same object, as before.
- **`GFixedSizePriorityQueueT` decides which items get a place before it copies them** (behaviour
  change): the archives of best individuals clone only what they keep, not the whole population in
  every iteration. The bulk forms of `add()` / `addClone()` therefore take a forward range (they read
  it twice), and a take-over leaves the handles of the items not kept with the caller. A full queue
  admits a better item at once also after a copy, move, assignment or load (the first item was
  dropped), a bulk insertion fills free places with the best items offered, and a replacing bulk
  insertion of which nothing is admissible throws with the queue left as it was (it was emptied).
  `setSortOrder()` orders the items held at once. A NaN evaluation is worse than every number,
  through `Gem::Common::isStrictlyBetter(x, y, sortOrder)`, which geneva's comparisons use too.
  An insertion is all or nothing: an item that fails to be taken (a clone that throws) leaves the
  queue as it was, and the queue's own items may be offered to it.
- **`GFixedSizePriorityQueueT::best()` / `worst()` / `at()` and its iteration hand out the item
  read-only** (source-breaking): they return or yield `T const &` for every storage policy (they
  handed out the stored handle, through which a pointer policy's item could be changed behind the
  queue's order). For the pointer policies `const_iterator` is a forward iterator over the items
  (rank access is `at()`); `addClone(q.begin(), q.end(), replace)` copies a queue's items, also
  into the queue itself. *Migration*: `q.best()->f()` is `q.best().f()`, `q.best().get()` is
  `&q.best()`; in a loop over a queue `item->f()` is `item.f()` and `item.get()` is `&item`.
- **Several public headers moved to sit with the layer they belong to** (source-breaking
  `#include`-path changes; update the paths). The flat-genome / entity headers moved from
  `geneva/ind/` to `geneva/genome/`; the constraint classes live in
  `geneva/genome/GConstraint.hpp`; the pluggable optimization
  monitors (`GPluggableOptimizationMonitors`) and the nested-EA refiner (`GPostProcessorT`)
  moved under `geneva/oa/`.
- **The vestigial "Flat" qualifier was dropped from the genome layer** (source-breaking;
  update any references to the old `*Flat*` names).
- **`METROPOLIS_SINGLE` keeps the best it evaluated** (behaviour change): a start parent that a worse child
  replaced in the first iteration was lost to the archive of the best individuals and to `bestGlobalFitness()`.
- **The best individual of an iteration of the ant colony optimization is one it evaluated** (behaviour
  change): `getBestIterationIndividual()` could return a start point of the archive that no ant of the
  iteration had reached, while `bestIterationFitness()` was that of the best ant.
- **A Pareto mode with one criterion ends**: once more candidates tied for the best than the archive holds,
  `trimByHypervolume()` did not return.
- **A finished parameter scan is not repeated when it is resumed** (behaviour change): a run resumed from the
  final checkpoint of a grid scan made the whole scan again. The same holds for a gradient descent that
  has ended: it made one more, empty iteration.
- **An algorithm that has done all its work ends, whatever its minima say** (behaviour change): a halt of the
  kind WORK_DONE of a criterion of the algorithm's own does not wait for `min_iterations` and `min_duration`. A
  finished parameter scan began again until they had passed, and with a limit on evaluations its run ended with
  an exception. The error estimation accepts both settings now.
- **A resumed run keeps its minima beyond a limit on evaluations** (behaviour change), as the run without a break
  does: until `min_iterations` and `min_duration` have passed it goes on, beyond `max_evaluations` and
  `max_run_evaluations` if need be. It ended with an exception ("leaves no room") or at once.
- **`cmaes` and `sepcma` write their final checkpoint also when a halt finds all samples of the iteration still
  out**: the iterations since the last numbered checkpoint were lost. Like the gradient descent, the simplex and
  the scan they copy themselves before every iteration while checkpoints are on. An algorithm of one's own that
  submits its whole population asks for the same with `keepsStateBefore_()`. The log gives the reason of a halt
  within an iteration, too.
- **A checkpoint whose name is that of the last one is kept**: an algorithm object that went on from its own final
  checkpoint and found nothing better deleted the new file as the one it replaces.
- **A second `optimize()` of one meta-EA object is a run of its own**: the look-ahead of `max_duration` counted
  the time of the runs before, and the number of orchestration threads stayed that of the first run.
- **The look-ahead of `max_duration` of the meta-EA counts the candidates of the next meta-iteration** (behaviour
  change): the first one evaluates the parents too, the later ones only the children, so after the first the
  estimate was too long and a run could end one meta-iteration too early.
- **`ONE_FIFTH` and `CSA` leave the step width of an iteration without a measurable child as it is** (behaviour
  change): with cross-over alone (`amalgamation_probability` 1) it shrank in every iteration.
- **Settings that were corrected or ignored are refused** (behaviour change): a `lambda` of 1 to 3 and a `mu`
  above `lambda` of sep-CMA-ES, a `growth_rate` with a `max_population_size` below the population size, and
  a profile specification of `GProgressPlotMonitor` for a parameter that is not of type `double`.
  *Migration*: 0 leaves `lambda` and `mu` automatic; set `max_population_size` where the population is to grow.
- **An adaption with the probability 0 returns** where `max_unsuccessful_adaptions` is 0 (no limit): it repeated
  without end. The individual is left as it is.
- **An individual that an adaption changed is always evaluated**: where a constraint refused the change and the
  repetitions changed nothing up to `max_unsuccessful_adaptions`, a child kept the fitness of its parent for
  its new values. The number of adaptions counts all repetitions.
- **sep-CMA-ES evaluates its start individual** (behaviour change): in the first iteration, beside the `lambda`
  offspring, as the other algorithms do. It counts for the best individuals, `quality_threshold` and
  `max_evaluations`, and takes no part in the update of the distribution.
- **`--start_individual` and `--best_individual` may name one file**, which a run then improves: the file
  was deleted before it was read. It stays until the best of the run replaces it. A run in which every
  evaluation fails ends regularly with `--best_individual`, too (`optimize()` threw), and a best file that
  cannot be written is refused when the run starts, not at its end.
- **A parameter scan goes on after an iteration none of whose points has a value** (behaviour change): it
  ended there, and the rest of the grid was left out. Such an iteration has no best individual and reports the
  worst case. A scan of which no point at all has a value ends early after its last point, and
  `on_unresolved` applies to that end. A `parameter_options` that names a parameter twice is refused.
- **Start individuals of different classes or layouts are refused** (behaviour change), whether `push_back()`, a
  content creator or a program that uses an algorithm alone gives them: parameters, groups and
  bounds must be the same, as for `--start_individual`. Values of two problems were mixed, or read past the end of
  the shorter one. *Migration*: build all start individuals with the same genome.
- **`registerDefaultAlgorithm(object)` runs the object**, as `addAlgorithm(object)` does; it ran a copy, whose
  results and monitors the program could not reach.
- **`GMetaEvolutionaryAlgorithm(ea)` takes over the adaption configuration of `ea`**, or the rules of its
  adaption file; the meta-EA derived a default instead.
- **`GOptimizer::optimize()` can be called again after it threw**: the individuals of the broken run stayed in
  the algorithm, which the next run refused.
- **`setParameterValues()` and `setFpParameterValues()` are all or nothing**: when one value was refused, those
  before it were already written, beside the fitness of the old ones.
- **The header of `GNeuralNetworkIndividual::writeTrainedNetwork()` may be included in several source files** of a
  program; its functions are `inline` now.
- **`GExternalPostOptimizer` takes the program's best only if it is not worse** than the individual (behaviour
  change), by the fitness of the first criterion and in the individual's own direction; else the individual stays
  as it is, with a log line. A program that does not evaluate its start, as `-a ps`, handed back a worse one, which was
  taken. The comparison is inexact where `config_overrides` changes how the program evaluates.
- **The stall action leaves the common step width of `ONE_FIFTH` and `CSA` alone** (behaviour change):
  `stall_counter_threshold` put the floating-point groups of all parents but the best back to their start values,
  while the controller steered one step width for all and `globalSigma()` reported it. The
  controller itself reacts to a stall. The int32 and bool groups, which adapt themselves under every step
  control, are still reset, and a run with both settings says so in a warning at its start.
- **Every start individual that fits is evaluated** (behaviour change): `ea`, `spso2011`, `acor` and `gsa` drew
  or recombined all slots but those of the start parents, or but the first, before the first evaluation, so that
  start individuals given with `push_back()`, by a content creator or by the algorithm before in a chain
  were lost. They now take part in the first iteration unchanged, as many as the population holds; one that
  repeats another before it is left out, except among the start parents of `ea` (`swarm` keeps every one).
  *What it means*: with a content creator that spreads its individuals the first iteration of `ea` is a sample
  of them instead of steps around the first two, a wider start and one generation of refinement less. Nothing
  changes if it makes the same individual every time. The same holds for the sub-runs of the in-process
  meta-optimizer, whose results shift if its individuals start at random. Algorithms that search from points
  (`cgd`, `nm`, `sepcma`) take as many as their settings say (`startIndividualsUsed()`); `GOptimizer` warns if
  more were given.
- **The Pareto modes of `ea` report the best fitness of the front they archive** (behaviour change):
  `bestIterationFitness()` was that of the best parent, while `getBestIterationIndividual()` comes from the front of
  the whole population. Both are the best of the front by the first criterion now. The stall counter, which
  follows this fitness, may run a little differently.
- **`ONE_FIFTH` and `CSA` refine below 0.001 of the range** (behaviour change): the global step width could fall
  to 1e-12, but every group lifted it to its `min_sigma`, 0.001 by default. `GaussSettings::min_sigma` may be
  automatic now (`OA::AUTOMATIC`, `"auto"` in an adaption file), which is the default: 1e-6 under the
  self-adaptive controls and 1e-12 under these two. A given number applies under every control,
  also to the global step width, so that `globalSigma()` is what the groups use. *Migration*: code that reads
  the field takes `min_sigma.valueOr(OA::DEFAULT_MIN_SIGMA)`; a start sigma below 1e-6 is refused under the
  self-adaptive controls when the algorithm adopts the configuration, unless `min_sigma` is given; an adaption
  file that states 0.001 keeps that limit, so remove the line to refine further.
- **`pareto_mode` of sep-CMA-ES is removed** (key `pareto_mode`; source- and
  configuration-breaking): it ranked the offspring by their dominance, but what the run gave back was ordered by
  the first criterion and no front. *Migration*: take `ea` with `sorting_mode` `MU_PLUS_NU_PARETO` or
  `MU_COMMA_NU_PARETO`. Every algorithm that optimizes the first of several criteria alone, `ea` in its other
  sorting modes included, says so in a warning at the start of its run; only `swarm` did.
- **A full Pareto archive keeps the best individual of each criterion** (behaviour change): the trim removed the
  individual with the smallest share of the hypervolume, which could be an end of the front that lies close to
  its neighbour. `getBestGlobalIndividual()` is now always the best by the first criterion. With fewer places
  than criteria the first criteria come first. The order in which an algorithm hands a front on follows the
  same rule: in a chain an algorithm that takes only a few individuals starts from the bests of the criteria.
- **The parameter-error estimate is an algorithm of its own: `errors` (`GErrorEstimation`).** It
  searches nothing: it takes the best individual of the algorithm before it in a chain (or of the
  start population), measures the curvature there through the process's consumer and gives the
  MINUIT-style HESSE errors, the covariance and the MINOS bounds in the user's units
  (`errorEstimate()` after the run, a `GHesseErrorResult`; in a chain the algorithm is reached through
  `GOptimizer::getRegisteredAlgorithms()`), and writes them to the log and to a JSON file
  (`result_file`, by default `./records/errors.json`). Run it after any algorithm: `-a ea,cgd,errors`.
  If a point it evaluates -- a probe, a point of a MINOS profile -- is better than the best individual
  by more than 1e-3 UP, that individual is not the minimum: the result says so (`minimum_not_reached`,
  `better_point`, `better_value`), the log warns, and the minimizer should run again from that point.
  It measures the raw value of the main criterion (never a sigmoid of it; a probe that violates a
  constraint under a policy other than `SIMPLE` ends the estimate with the reason), adapts each step
  until f rises by about 0.01 UP, measures a parameter at a bound one-sided (`at_bound`) and reports a
  MINOS bound that reaches the end of the range as `AT_LIMIT` (`minos_low_status`,
  `minos_high_status`); MINOS re-minimises its profiles by Newton steps and reports one that does not
  converge. Where another parameter reaches the end of its range on the way, it rests there and the profile
  goes on over the others (projected Newton steps, Bertsekas 1982), for the contours as well; it ended as
  `NOT_CONVERGED`. The bound is valid, but the symmetric error does not describe it:
  `minos_low_others_at_bound`, `minos_high_others_at_bound` and the contours' `others_at_bound` name the
  parameters that stood at their bound, as the log and the result file do. A probe where the objective has no value (the worst case, an infinity) is no curvature 0, and
  neither is a difference that is lost in the rounding of a large function value: the step is changed, the
  last measurement stands, and a parameter or pair that stays without one is named in `problem`. A small
  fall of the objective beside the point, less than a quarter of the rise aimed at, may be noise and
  enlarges the step as a small rise does. Only a parameter whose measurement was one-sided is marked as at
  a bound, not one the objective does not depend on.
  A Hessian that is not positive definite (a saddle, a flat combination such as a + b) gives
  no covariance, with the reason in `problem`; it is judged with a unit diagonal, so that one parameter
  known much better than another is no flat direction, and a parameter without any curvature is named;
  each error says whether it is profiled or
  parameter-fixed; the condition number is the eigenvalue ratio with a full Hessian. A maximized
  objective is reported in the user's sign (`maximized`). Its configuration file
  `GErrorEstimation.json` holds `mode` (`DIAGONAL`, `FULL` -- the default --, `MINOS`),
  `error_definition` (UP), `first_step` (the first curvature step, 0.1 per mill of the range),
  `max_full_dimension` and `result_file` (two runs in one directory share the default file), and two
  options that evaluate the objective away from the minimum: `ellipse_check`, on by default, checks
  the quadratic model at both ends of each principal axis of the error ellipsoid, where it predicts a
  rise of UP, and reports the measured rises, the largest deviation and whether it lies within
  `ellipse_tolerance` (`ellipse_axes`, `ellipse_max_deviation`, `ellipse_holds`; an end outside a
  range is not evaluated, a failed check is warned about; it costs 2n evaluations and finds errors that a
  noisy objective makes wrong); `contour_pairs` (pairs `"i,j"`, with
  `contour_levels` in units of UP and `contour_points`) computes MINUIT-style profile contours, all
  other parameters minimized again at every point (`contours`; a contour that reaches the end of a
  range is cut there, `AT_LIMIT`), at a cost of about 40 profile minimizations per point. *Migration (from 2.0.0-beta1)*: conjugate gradient descent
  has no error estimate any more -- its keys `error_estimation` and `error_definition` are refused with
  a message that names `errors` (`registerRetiredKey()` of `GParserBuilder` is how a key that went
  elsewhere is refused), `lastErrorEstimate()` and `ErrorEstimationMode::NONE` are gone, and
  `ErrorEstimationMode` lives in `geneva/oa/GErrorEstimation.hpp`. Add `errors` after `cgd`; the
  result was in the normalized coordinates, it is in the user's units now.
- **The standalone gradient descent ("gd") is gone.** Plain gradient descent survives as
  the steepest-descent (β = 0) mode of the conjugate gradient descent (`cgd`);
  `GGradientDescent_PersonalityTraits` was removed with it.
- **`GRandomFactory::init()` was removed.** It had been an empty formality for a long
  time: constructing the factory singleton (`Gem::Hap::randomFactory()`) is all that is
  needed, and the producer threads start lazily on the first container request. Drop the
  call; `finalize()` is unchanged.
- **`Gem::Hap::resetRandomFactory()` was removed** (along with the factory's internal
  single-instantiation trap). The random-number factory is a process-global, thread-safe
  singleton handed out by `shared_ptr` and shared for the life of the process; there is no
  sound way — and no need — to drop and rebuild it mid-run (randomness is non-deterministic
  by design, the producer-thread count has its own setter, and the singleton's destructor
  joins the threads at static teardown). Access it only through `Gem::Hap::randomFactory()`.
  The generic `Gem::Common::GSingletonT<T>::reset()` is unaffected.
- **`hap/GXoshiro256ppSIMD.hpp` is no longer installed.** It defined nothing outside hap's own
  build, whose private definitions select the AVX2 or NEON engine; the header is now a private
  source of the library. Use `Gem::Hap::GXoshiro256pp` or a proxy (`GRandomT`) instead.
- **hap: `GRandomLeasePool` is `GRandomProxyPool`** (source-breaking against the betas): the pool lends ordinary
  random-number proxies and is no source of its own. The function is `randomProxyPool()`, the header
  `hap/GRandomProxyPool.hpp`; `acquire()` and its `GLease` are unchanged.
- **`Gem::Hap::bi_normal_distribution::reset()` has the standard meaning** (behaviour change):
  it discards cached values, as the standard distributions do, and keeps the parameters.
  Restoring the parameters of the construction is `restoreParams()`. The class is now
  assignable. The bi-Gauss adaption's "no change" nudge follows the direction of the step.
- **The `execMode` enum is gone.** It was the selector of the removed per-algorithm
  broker parallelization model; under the one-consumer model the choice is simply which
  consumer the process registers. The direct-mode examples/benchmark keep their numeric
  `--parallelization_mode 0|1|2` command-line option (now a plain integer).
- **The self-test hooks are gone; test code left the libraries** (source-breaking for any class
  that implemented them). `modify_GUnitTests()`, `specificTestsNoFailureExpected_GUnitTests()`
  and `specificTestsFailuresExpected_GUnitTests()` are no longer members of
  `Gem::Common::GCommonInterfaceT`, and the `GEM_TESTING` macro, `common/GSelfTestable.hpp` and
  `common/GUnitTestFrameworkT.hpp` no longer exist. The libraries contain no test code and do
  not depend on Catch2. To port a class:
  - its modification for the generic tests becomes an optional, public, non-virtual
    `bool modifyForTest()`, always compiled. The roots carry one (`GGenome`,
    `GOptimizationAlgorithmBase`, `GPositionPersonalityTraits`, `GMonitorBase`,
    `GConstraint`); a class that adds members
    declares its own, calls its base's and changes its own members;
  - its `specificTests*` bodies become ordinary Catch2 test cases in its own test program;
  - the standard tests come from the installed header `common/testing/GStandardTests.hpp`
    (namespace `Gem::Common::Testing`: `checkRoundTrips<T>()`,
    `checkMisuse<T>()`, `makeTestObject<T>()`, `GEqualityPrinter`).
    They find `modifyForTest()` with a `requires` expression. A type whose function returns false
    fails them, and so does a type without one, unless `unchangeable_for_test_v<T>` is specialized
    with the reason; it is then tested unchanged, without the round-trips that need a changed
    object. A specialization of `makeTestObject` is written in namespace `Gem::Common::Testing`.
  The test individuals `GTestIndividual1/2/3` are no longer installed.
- **A custom optimization algorithm no longer has to override `actOnStalls_()`.** The
  hook now has an empty default on `GOptimizationAlgorithmBase`; override it only when
  the algorithm actually reacts to a stall (as the parent-child EA base does).
- **Geneva's enums stream through one shared operator template** (`GCommonEnums.hpp`)
  instead of per-enum hand-written `operator<<`/`operator>>` pairs. The textual form (the
  underlying number) is unchanged, so configuration files and archives are unaffected; only
  code that took the address of one of the old operator functions needs adjusting. Every enum
  with a name table (below) streams this way; its values are those of the table, and the
  reader fails on a number that is none of them. courtier's own `operator>>` for
  `ProcessingStatus`, which took any number, is gone.
- **The names of an enum's values are written once, in a table next to the enum**: a
  `constexpr` function `gem_enum_names(E)` in the enum's own namespace, found by
  argument-dependent lookup (`GCommonEnums.hpp`), read by `enumName(value)` and
  `enumFromName<E>(text)`; the per-enum functions that spelled the names out again are gone.
  The printed names are unchanged. Removed: `Gem::Common::serModeToString()`,
  `Gem::Common::Record::to_string(ColumnType)`, courtier's `psToStr()`, `fkToStr()` and
  `GPU::toString(BackendKind)`, dietrich's `to_string(PlotKind)` and `to_string(LegendSample)`,
  and the meta-optimizer's protected `getClearTextMOT()` -- call `Gem::Common::enumName()`
  instead. A number cast to an
  enum that is none of its values prints as `<invalid value N>`. A user-defined enum gets names
  by a `gem_enum_names()` that returns its value/name pairs; a table that names a value or uses a
  name twice does not compile. The table is the enum's value range: the separate value list
  `Gem::Common::SERIALIZATIONMODES` is gone. A test pins the names with
  `Gem::Common::Testing::checkEnumNames<E>()`, or checks them against the enumerators' spellings with
  `checkEnumNamesAreSpellings<E>()` (`common/testing/GStandardTests.hpp`).
- **Helpers for tests of your own** in `common/testing/` (`Gem::Common::Testing`): `checkSettingKeys<S>()`
  (`GSettingsKeyTests.hpp`: each key of a settings struct holds the member it names), `scratchDirectory()` (an
  empty directory of this process), `eventually()` (a bounded wait), `GCapturedStream` (what `std::cout`,
  `std::cerr` or `std::clog` receives), `GCapturedLog`, and `inChild()` (a part of a test in a child
  process, ended after a time limit) with `awaitChild()`.
- **The optimization algorithms' population-sweep hook `runFitnessCalculation_()` was
  renamed to `evaluatePopulation_()`** (a protected virtual on
  `GOptimizationAlgorithmBase`; source-breaking for an out-of-tree algorithm that
  overrides it). The old name referenced the removed `fitnessCalculation()` user hook.
- **`ValidityCheckCombinerPolicy` is `ConstraintCombinerPolicy`** (values `MULTIPLY_INVALID`, `ADD_INVALID`
  unchanged), named like `GConstraint`, `GConstraintCombiner` and the key `constraint_combiner_policy`.
  *Migration:* rename.
- **`OA::GLabelConfigHandle` is `OA::GGroupSelectionHandle`**: the handle that `forLabel()` and
  `forContainer()` return configures the groups a label or a container selects. *Migration:* rename.
- **courtier: `executor_status_t` is gone**: the submission entry point `workOn` returns the
  outcome of every slot (`GBatchOutcome`, see section 5).
- **Two benchmark directories were renamed** for the same reason: `GBrokerOverhead` →
  `GConsumerOverhead` and `GBrokerSanityChecks` → `GConsumerSanityChecks` (the
  executable names change accordingly). Both, and `GSerializationOverhead`, are short tests
  that run in about a second, and moved from `libs/geneva/benchmarks` to
  `libs/geneva/tests/PerformanceTests`; they are installed below `tests/geneva/PerformanceTests`.
- **`GMPMCQueueBackendBenchmark --quick` does its sweep with 200000 items per row** (it was a
  million), so that the short run, which is its registered test, takes seconds.
- **common: `GLogger` is no longer a class template.** The single streamer type it ever
  produced (`GLogStreamer`) is now fixed; code naming `GLogger<GLogStreamer>` drops the
  template arguments. The logger singleton (`GEM_LOGGER`) and all streaming behavior are unchanged.
- **common: two concurrency classes carry names that say what they are** (source-breaking):
  `GSPSCStagingRingT` is `GSPMCStagingRingT` (one producer, any number of readers; header
  `common/concurrency/GSPMCStagingRingT.hpp`), and `GCompletionLatchT` is `GCompletionLatch`
  (no template; header `common/concurrency/GCompletionLatch.hpp`). Their behaviour is unchanged.
- **`describeException()` moved from courtier to common** (source-breaking):
  `Gem::Courtier::describeException(std::exception_ptr)` is `Gem::Common::describeException()`
  in `common/GExceptions.hpp`, so that every library can say what an exception says; its header
  `courtier/GCourtierHelperFunctions.hpp`, which held nothing else, is gone. Its behaviour is
  unchanged.
- **common: a log target implements one function** (source-breaking for a user's target):
  `GBaseLogTarget::log(message, severity, source)`, the source empty for a message without one,
  in place of the four overloads `log()` and `logWithSource()` with and without a severity.
  `GLogger::log()`, `GLogger::logWithSource()`, `withSource()` and the macros are unchanged.
- **common: the parser's reference-parameter proxy classes were removed**
  (`GFileReferenceParsableParameterT` and its vector/array siblings). The
  `registerFileParameter(name, reference, default, ...)` overloads are **unchanged** —
  they now assign through the callback proxy internally; the on-disk config format is
  identical. The test-only helpers `configureFromFile()` and `GParserBuilder::cl_at()`
  were removed as well, and so were the base classes the two kinds of proxy had shared
  (`GSingleParmT`, `GCombinedParT`, `GVectorParT`, `GArrayParT`): each is folded into its one
  remaining proxy class (`GFileSingleParsableParameterT` and its siblings), whose constructors
  without a comment are gone too, as is the helper `GParsableI::makeVector()` (a braced list
  does the same).
- **common: a manipulator streamed into the comment of a parameter applies to what follows it**
  (`parameter << "0x" << std::hex << 255` gives "0xff"); it had no effect.
- **dietrich: the public headers no longer re-export all of `Gem::Common`** (the former
  `using namespace Gem::Common;` in every header). The specific common names dietrich's
  own API uses are still imported per-name; a consumer that relied on the blanket
  re-export for its *own* unqualified use of common names must now qualify or import
  them itself.
- **dietrich: the JSON of a plot spec and of the NPZ manifest is written through Boost.JSON.**
  Numbers keep their full precision (a range of `1e-7` was written as `0.000000`), every
  control character in a label is escaped, and the decimal sign no longer follows the locale.
  `GPlotSpec::toJsonObject()` returns the spec as a `boost::json::object`; `toJson()` is its
  text, indented as `Gem::Common::prettyPrintJson()` writes it. **Removed:**
  `GPlotSpec::jsonEscape()`.
- **Pools start the threads asked for.** Every pool starts the number of threads it is given (0:
  one per hardware thread); nothing counts them across pools or warns about their sum — users
  choose the thread counts.
- **courtier: no pause of a worker after NO_WORK.** A worker's request waits at the server, so
  there is no NO_WORK and no pause after it: `GMPICONSUMERWORKERNODERETRYINTERVALLOWERBOUNDARYMSEC`
  / `...UPPERBOUNDARYMSEC` are **removed**. The pauses, time limits and defaults of the networked
  consumers are named constants in `courtier/GCourtierEnums.hpp`.
- **courtier: the frame protocol.** A connection begins with the server's greeting (`HELLO`: the
  commit of the server's Geneva sources, `Gem::Common::gemCommit()`, the keep-alive interval
  and the Geneva release, `GEM_VERSION_STRING`); a client built from another commit ends with a
  message that names both releases and both commits; before it closes it sends its own `HELLO`,
  and the server logs once which client has left, naming both builds. The fields of the `HELLO` keep their binary
  layout from release to release, and new ones are only appended, so that a client can read the
  greeting of a server of another release.
  Every Geneva build knows its commit: from git (`-dirty` appended when a tracked file has
  changed), else from the file `GEM_COMMIT`, which `git archive` fills in and a build that
  copies the sources without `.git` writes (the container build: the build argument
  `GEM_COMMIT`); a tree without either does not configure. The `HELLO` names the identity of
  the user's program as well (`Gem::Common::programIdentity()`): a client whose program has
  another one ends in the same way; where one side has none, the program is not checked and the
  client says so once in its log. `GEM_STAMP_PROGRAM(<target> [IDENTITY <text>])` of Geneva's
  CMake support stamps an executable with the commit of the project's own sources or a text of
  one's own; the quick start's template stamps its programs. An option of the program that
  changes what it sends (float or double parameters, say) is not seen in the commit: such a
  program names it in its `IDENTITY`. A
  client asks for one item with `PULL`, the server answers with one `WORK`, and a client returns an
  item with `RESULT`, which asks for nothing. The frame kinds `NO_WORK`, `RETURN` and `UNREADABLE`
  are gone, and so are the client's files of results it could not deliver (`--beast_undeliveredDir`,
  `--mpi_undeliveredDir`,
  `clientUndeliveredDir`) and the option `lookAhead` of `GPeerClientOptions`.
- **courtier: the websocket consumer and client gained shared bases** — `GWebsocketConsumerT`
  derives from `GPeerConsumerT` (the server's shell over any transport) and `GWebsocketClientT`
  from `GPeerClientT` (the client over any transport, on `GBaseClientT`).
  Public construction and options are unchanged; only code naming the old direct base classes is
  affected.
- **courtier/geneva: the client data template was removed** (`GBaseClientT`'s constructor
  taking `additionalDataTemplate`, `loadDataTemplate()`, and `loadConstantData()` /
  `loadConstantData_()` on `GProcessingContainerT` and `GGenome`); no transport applied it.
  Constant problem data is loaded in every process (the `prepare()` of the launcher's program).
- **geneva: `GExternalEvaluatorIndividual::setDataType()` / `getDataType()` and
  `GEEI_DEF_DATATYPE` were removed.** The two accessors were declared but never defined, so no
  program could have called them. The `dataType` field of the exchange file names the kind of
  message and is fixed by the operation that writes it; it is not a property of an individual.
- **courtier: `GProcessable::graftOaScratchFrom()` / `graftOaScratchFrom_()` are
  `graftRetainedStateFrom()` / `graftRetainedStateFrom_()`.** The hook takes back from the
  originally-submitted item the state that does not travel on the wire; courtier names it for
  that, not for the use Geneva makes of it. A work-item class that overrides the hook renames
  its override.
- **common: `convertSmartPointer()` and `Gem::Common::erase_if()` were removed.**
  `g_ptr_conversion()` is the one pointer conversion (the template arguments in the same order;
  an empty pointer comes back empty instead of throwing in a Debug build); `std::erase_if`
  replaces `erase_if`.
- **common: `objectFromString()`, earlier `sharedPtrFromString()`, throws on a string it cannot
  decode.** It returned an empty pointer and logged a warning; the decode error (a
  `Gem::Weft::GWeftException`, or another `std::exception`) now reaches the caller, as with
  `objectToString()`.
- **geneva: the build options `GENEVA_ALGO_SA`, `GENEVA_ALGO_SWARM`, `GENEVA_ALGO_CGD`,
  `GENEVA_ALGO_NM` and `GENEVA_ALGO_PS` were removed.** Every algorithm is always built; an
  algorithm of one's own is added as a loadable module.
- **geneva: `GEndOfPar` was removed** from `GParameterScan.hpp`; nothing threw or caught it.
- **geneva: `ParSet`, `SingleParameter` and `singleBPar`, `singleInt32Par`, `singleFPar`, `singleDPar` were
  removed** from `GParameterScan.hpp`; the scan no longer hands out its points as such sets.
- **common: one way to raise an error, reported where it is handled** (source-breaking). An
  error is raised with `throw gem_exception(g_error_streamer() << ...)`; the message names the
  time, file, line and function of the throw. `raiseException`, the `GEXCEPTION` manipulator,
  `GLogger::throwException()` and the first two arguments of `g_error_streamer` (`DO_LOG` /
  `NO_LOG`, `timeAndPlace()`) are gone. Nothing is logged at the throw: an error a caller handles
  prints nothing, and one is written to the log and to `GEM-EXCEPTION.log` once, where it ends a
  task (the new manipulator `GEM_ERROR`, which does not throw) or the program (the fatal report).
  `LogType::EXCEPTION` is now `LogType::ERROR_REPORT`.
- **common: a check is written one way, and the `DEBUG` macro is gone.** A check calls
  `Gem::Common::checkThat(condition, message...)` from `common/GChecks.hpp`, which checks in every
  build, or `GEM_DEBUG_CHECK(condition, message...)`, which checks only without `NDEBUG`; both throw
  `gem_exception` with the place of the check. Debug builds no longer define `DEBUG`: the checks it
  switched on now run in every build, except the costly ones (the `dynamic_cast` of
  `g_ptr_conversion()`, loops over a population, a check per random number or per parameter read),
  which follow `NDEBUG`. Code that tested `DEBUG` tests `NDEBUG`.
- **common: external programs are started without a shell** (behaviour change).
  `Gem::Common::runExternalCommand` starts the program through Boost.Process with an argument
  vector instead of `system()`: each argument arrives unchanged, spaces included, and shell syntax
  (pipes, redirections, `$VAR`, globs, quotes) is no longer interpreted -- a program that needs it
  is given a script. A name without a directory part is still looked up in `PATH`. It raises
  `gem_exception` when the program is not found or cannot be started; what it returns is the next
  entry. `GExternalEvaluatorIndividual` passes file names without the quotes it used to add for the
  shell, and splits its `custom_options` at whitespace into separate arguments; quotes in them are
  not interpreted.
- **common: `runExternalCommand()` takes limits and returns how the program ended; a run with file
  exchange is a building block.** The signature is now `GProgramResult runExternalCommand(program,
  arguments, output_file, GProgramLimits const &limits = {})`; the `int` return and the
  `full_command` out-parameter are gone. `GProgramLimits` gives the working directory, a wall-clock
  `time_limit`, `end_on_stop_request` and the `grace` between SIGTERM and SIGKILL. `GProgramResult`
  says how the program ended (`ProgramEnd`: `EXITED`, `SIGNALLED`, `TIME_LIMIT`, `STOP_REQUEST`), its
  exit status or signal number (the old `int` could not tell `exit 15` from SIGTERM), the `command`
  as a shell would show it, and the `duration`. A relative program path is taken relative to the
  caller's working directory. New in `common/GFileExchangeRun.hpp`: `GRunDirectory`, a directory of
  its own per run that is removed at its end unless kept, and `runWithFileExchange(GFileExchangeSpec,
  parent)`, which writes the inputs into such a directory, optionally links the entries of a template
  directory into it, runs the program within its limits (inside the directory or not), and returns
  the result file's content only after an exit with 0 -- an interrupted run gives no result -- with
  the tail of the program's output for messages (`GFileExchangeResult`). The paths of the inputs and
  of the result stay within the run directory (`../a.json` is refused), and neither they nor the
  file of the program's output are ever links into the template directory.
- **geneva: the external evaluator exchanges its files in run directories, has a time limit, and
  counts its results right.** `GExternalEvaluatorIndividual` runs `--setup`, `--evaluate` and
  `--archive` through `runWithFileExchange()`: each exchange gets a directory
  `<program>-<UUID>` in the working directory, the file names passed to the program are absolute
  (`--input=<dir>/<parameter_file>.json`, `--output=<dir>/result.json`, `<dir>/setup.json`), the
  program keeps the caller's working directory, and the directory is removed afterwards, also when
  the step fails (a failed setup or archive left its file behind). `parameter_file` is now the name
  of the parameter file in that directory; `remove_exec_temporaries false` keeps the directories.
  New key `evaluation_time_limit` (seconds, 0 = none, the default): a program that runs longer is
  ended (SIGTERM, SIGKILL after 10 s) and the evaluation counts as failed; before, a hung program
  blocked its thread for ever. A program with more than one result (`n_results` > 1) failed every
  evaluation; its results are now stored. `init_values random` had no effect -- every individual
  started at the values of the setup; each produced individual now starts at random values within
  the bounds when the setup asks for it (`initRandom`, else `init_values`); a setup that asks it
  for only some variables is refused. A setup whose `nVars` differs from the number of its `vars`
  is refused instead of being cut short. A failing `--finalize` is reported instead of ending the
  program. Error messages name the command, say whether the program exited or was ended by a
  signal or the time limit, and carry the last lines of its output instead of all of it. New
  accessors `setEvaluationTimeLimit()` / `evaluationTimeLimit()`.
- **geneva: `Go2` is `GOptimizer`** (source-breaking; the behaviour is unchanged). The "2" of the
  old name was a pun on `goto`, not a version. What a user changes:
  - the class `Gem::Geneva::Go2` is `Gem::Geneva::GOptimizer`, its header `geneva/Go2.hpp` is
    `geneva/GOptimizer.hpp`;
  - its configuration file `config/Go2.json` is `config/GOptimizer.json` (the renaming changes no key;
    an existing `Go2.json` is not read -- rename it). The default of
    `GOptimizationDescription::configFile` and the file of a program's `GLauncherT` follow;
  - the snippet anchors the manual reads: `adaptors-go2-register`, `go2-long-form`,
    `go2-user-options#1..3`, `go2-chain#1..2` and `go2-main-quickstart` are
    `adaptors-goptimizer-register`, `goptimizer-long-form`, `goptimizer-user-options#1..3`,
    `goptimizer-chain#1..2` and `goptimizer-main-quickstart`.
- **geneva: `optimize()` returns a reference to the optimizer**, for every optimization algorithm
  and for `GOptimizer` alike (`GOptimizerIT<T>::optimize()` returns `T &`, was a `const` pointer;
  source-breaking where the result was used): a result is read in the same expression,
  `go.optimize().getBestGlobalIndividual<T>()` instead of `go.optimize()->...`; a call that ignores
  the return is unchanged. An algorithm's `optimize()` returns `GOptimizationAlgorithmBase &`.
- **geneva: an algorithm factory's `get()` works without a template argument.**
  `GOAFactoryT::get<target_type>()` defaults `target_type` to the factory's product type, so
  `factory.get()` compiles on a concrete factory (it did not: the member template hid the base's
  `get()`) and returns what `get()` returns through the `GFactoryT` base. `get<T>()` is the way to
  an algorithm; `provide()` stays as the algorithm store's interface.
- **common: a `GFactoryT` refuses an empty product.** When `getObject_()` returns an empty pointer,
  `get()` (and with it every algorithm factory's `get()`, `get<T>()` and `provide()`) and
  `writeConfigFile()` throw `gem_exception` before `configureProduct_()` sees the pointer; before,
  `configureProduct_()` received it and a dereference there crashed.
- **common: a `GFactoryT`'s product has one owner.** `get()`, `operator()()`, `get_as<T>()` and an
  algorithm factory's `get<T>()` return `std::unique_ptr` (was `std::shared_ptr`); a derived
  factory's `getObject_()`, `get_()` and `configureProduct_(std::unique_ptr<prod_type> &)` follow.
  `auto p = factory.get()` and passing the result straight on into a `std::shared_ptr` compile as
  before; where a named product is to be shared, write `std::shared_ptr<T>{std::move(p)}`.
  `g_ptr_conversion()` has overloads for a non-const raw pointer and for a `std::unique_ptr` (which
  passes the ownership on).
- **geneva: `GMETAOPT_DEF_INDCONFIG` was removed** from `GMetaOptimizerIndividualT.hpp`; nothing
  read it.
- **common: `from_string<T>()` throws on a text that is not one value of `T`.** It replaced
  `boost::lexical_cast` but returned whatever the stream had read: "abc" as 0, "12abc" as 12, "1.5"
  as the integer 1, "-1" as an unsigned 4294967295. It now throws `gem_exception` naming the text
  and the type, and so do `splitStringT<>()` and `environmentVariableAs<>()` (which names the
  variable). The reader is the new `Gem::Common::parseWhole<T>()`, which returns an empty
  `std::optional` instead of throwing; configuration values, the parameter-scan specification and
  the record sinks read numbers through it. Surrounding white space and a leading `+` are
  accepted; a `std::string` is the text unchanged (it was its first word), `std::int8_t` and
  `std::uint8_t` are read as numbers (they were read as a character), a `bool` is `true`, `false`,
  `1` or `0`, and "inf" and "nan" are read as numbers. `narrow<>()` refuses a change of sign at
  equal or larger width (`narrow<std::size_t>(-1)`) and a NaN.
  `to_string()` of a floating-point value writes the shortest text that reads back as the same
  value ("0.1", was "0.10000000000000001"); help texts and string-typed configuration values
  change accordingly.
  `touch_time()` appends its content to an existing file and sets its last-write time; it used to
  empty the file.
- A line of a data file is read as a whole as well, by the new `Gem::Common::parseNumbers<T>()`: the data file of
  `GLineFitIndividual`, the tables `GSpeedupFigure` draws, the stored serial reference of the speed-up benchmarks and the
  start population of the example `cuda-worker` refuse a line with a decimal comma, trailing text or a number too many
  ("1 2,5", "1 2abc", "1 2 3"), which was read as other numbers before.
- **common: `narrow<>()` throws `Gem::Common::GNarrowingError`**, a `gem_exception`, where it
  threw `std::overflow_error`; a caller that catches `gem_exception` catches it. Code that caught
  `std::overflow_error` catches `GNarrowingError` (or `gem_exception`) instead.
- **common: the limit passed to `compare()` is applied.** `compare(cp, FP_SIMILARITY, limit)` and
  the free `compare()` used 1e-5 for every floating-point member, whatever `limit` said; the limit
  now reaches every member, the parent slices, the elements of container members and
  `GContainerT::compare_base()`. 1e-5 (`CE_DEF_SIMILARITY_DIFFERENCE`) stays the default. The limit
  travels in the token: `GToken` takes it as a third constructor argument (`limit()` returns it),
  and `compare_t()` compares under it. A hand-written `compare_()` creates its token with the
  `limit` it receives, `GToken token("MyClass", e, limit)`; `identity` no longer carries a limit
  (its constructor takes the two items and their names). `GEqualityPrinter` of the standard tests
  applies the limit it is made with; its overloads that compare a `GValueContainerT` with a
  `std::vector` of its values did not compile and do now.
- **common: in `compare()` two NaN are equal.** `compare()` checks the equality of object states,
  so an object that holds a NaN now equals its clone and itself after a round trip; a NaN and a
  number differ under every expectation. Two equal infinities are similar as well (they failed
  `FP_SIMILARITY`, their difference being NaN).
- **common: `compare()` takes unordered containers by their `==`.** `std::unordered_set`,
  `std::unordered_map` and their multi forms were compared in iteration order, so two equal
  containers with different bucket counts were reported as different. A `std::map` (whose pairs
  cannot be printed) did not compile in `compare()`; it does now.
- **common: the struct type traits of `GTypeTraitsT.hpp` were removed.** `has_compare_member`,
  `has_clone_member`, `has_load_member` and `has_gemfony_common_interface`: the second and third
  were false for every class of the common interface (it overloads `clone()` and `load()`), and
  nothing in the collection used any of them. A type is tested with the concept
  `gemfony_common_interface<T>` (was `has_gemfony_common_interface<T>::value`).
- **common: the standard tests use an object after each copy.** A type with a public member
  `useForTest()` (its result compared with `==`, concept `UsableForTest`) is used by
  `checkRoundTrips()` before and after each copy, clone, load, assignment and round trip; copy and
  original must give the same result. It finds a member kept outside the compared ones (a cache)
  that a load forgot to renew, as `GFactoryT::load()` once kept its parse cache.
- **common: `getRegressionParameters()` fits around the means of the points.** For x values far from 0
  against their spread, such as time stamps, slope and errors were lost in rounding.
- **Numbers at the edge of their type** (behaviour changes in rare cases): `setSettingValue()` refuses 2^64 for
  a 64-bit setting (it became 9.2e18); a knob of the type `int` and the `cap` of a tuning description
  refuse numbers beyond 32 bits; a knob on a log scale stays inside its range (`metaKnobValues()`); `q` of
  the ant colony is at least 1e-150; a `quality_threshold` of NaN is refused (it ended the run in
  iteration 1); `mean()` and `standardDeviation()` of floats add up in double.
- **common: the range checks refuse NaN.** NaN lies in no range: `checkRangeCompliance()` returns
  `false` for it, `checkValueRange()` throws (also in its warn-only mode, so a NaN is never
  returned as a valid value) and `enforceRangeConstraint()` throws instead of keeping it. Before,
  all three let it pass. A NaN boundary is refused like a lower boundary above the upper one, and
  `checkValueRange()` now refuses such boundaries as well (in warn-only mode it warned). The three
  share one statement of the range rules; `checkRangeCompliance()` and `checkValueRange()` are one
  template each for all arithmetic types, and the integral `checkValueRange()` takes a variable
  name like the floating-point one.
- **common: `GContainerT::count()` and `find()` by value work for unique storage.** The two
  overloads that take a `std::shared_ptr` to the reference value did not compile for
  `GUniquePtrContainerT`; they now search both pointer storages alike (only elements of the
  reference value's type or derived from it can match, empty slots match nothing).
- **common: `copyCloneableSmartPointerContainer()` is one template over the smart pointer.** The
  `std::shared_ptr` and `std::unique_ptr` versions were the same body twice; the one template
  (parameters: the smart-pointer type, the container template) also copies containers without
  random access such as `std::list`, which did not compile when the target grew.
- **common: the object streams and `objectToString()` (earlier `sharedPtrToString()`) write one
  format.** `toString()`, `toStream()` and `toFile()` of an object of the common interface write the
  text `objectToString()` writes for it, so `fromString()` reads a string of `objectToString()` and
  `objectFromString<>()` one of `toString()`. Both free functions refuse a serialization mode other
  than `BINARY` and `JSON` with a `gem_exception` (an empty pointer was returned before). A string or a
  file that goes on behind the object is refused in both modes, as is a checkpoint; `BINARY` read the
  object and said nothing of the rest. `fromString()`,
  `fromStream()` and `fromFile()` refuse an archive that holds an empty pointer instead of an object with a
  `gem_exception`; they passed the empty pointer on to `load_()`.
- **common: a named value as archive text, `archiveToString()` / `archiveFromString()`, and as a
  file, `archiveToFile()` / `archiveFromFile()`.** They write a value of any type the GArchive
  codecs know under the name given, in the codec the serialization mode names, and read it back;
  the file is replaced as a whole. `archiveFromFile()` refuses a file that goes on behind the value, and
  `archiveFromWholeString()` such a text; `archiveFromString()` leaves the rest of a `BINARY` text
  alone. `objectToString()`, courtier's frames, geneva's checkpoints,
  the wire blob of a genome layout and the training data of the neural-network individual are
  written with them; their bytes are unchanged. A serialization mode other than `BINARY` and
  `JSON` is refused with a `gem_exception` in both directions everywhere: a frame took it for
  the binary codec, a checkpoint for JSON. A missing training-data file is reported by
  `networkData::loadFromDisk()` with the same message as one it cannot decode.
- **common: its names live in `Gem::Common`, its macros begin with `GEM_`, the logger names its two streamers.** The exception classes, the error streamer, the
  logger's singleton type and the stream operator of `gem_exception` were in the global
  namespace; they keep their names and move into `Gem::Common`. Code outside that namespace
  qualifies them (`catch(const Gem::Common::gem_exception &e)`); the stream operator is found
  through its argument.

  | Before | Now |
  |---|---|
  | `gem_exception` | `Gem::Common::gem_exception` |
  | `g_expectation_violation` | `Gem::Common::g_expectation_violation` |
  | `g_error_streamer` | `Gem::Common::g_error_streamer` |
  | `log_singleton` | `Gem::Common::log_singleton` |
  | `operator<<(std::ostream &, const gem_exception &)` | the same, in `Gem::Common` |

  The macros of common carry the collection's prefix `GEM_`, so that they cannot collide with a
  name of a user's program:

  | Before | Now |
  |---|---|
  | `glogger` | `GEM_LOGGER` |
  | `glogger_ptr` | `GEM_LOGGER_PTR` |
  | `GERROR` | `GEM_ERROR` |
  | `GWARNING` | `GEM_WARNING` |
  | `GLOGGING` | `GEM_LOGGING` |
  | `GFILE` | `GEM_FILE` |
  | `GSTDOUT` | `GEM_STDOUT` |
  | `GSTDERR` | `GEM_STDERR` |
  | `GTERMINATION` | `GEM_TERMINATION` |
  | `LOGEXIT(code)` | `GEM_LOGEXIT(code)` |
  | `IDENTITY(x, y)` | `GEM_IDENTITY(x, y)` |
  | `IDENTITY_CAST(t, x, y)` | `GEM_IDENTITY_CAST(t, x, y)` |
  | `G_DEPRECATED(message)` | the standard attribute `[[deprecated("message")]]` |
  | `MIN_BOOST_VERSION` | `GEM_MIN_BOOST_VERSION_NUMBER` |

  The logger's call operator had two meanings by the type of its argument, and a string literal
  fitted both (it did not compile). It is replaced by two named functions:

  | Before | Now |
  |---|---|
  | `glogger(std::string{"name"})` | `GEM_LOGGER.withSource("name")` |
  | `glogger(std::filesystem::path{"file"})` | `GEM_LOGGER.toFile("file")` |
- **common: `Dimensions` and `DEFAULT_N_BINS_GPD` were removed** from `common/GCommonEnums.hpp`
  (source-breaking); only plotting used them. A histogram's default number of bins is
  `Gem::Dietrich::DEFAULT_N_BINS` (`dietrich/plotting/GPlotSpec.hpp`).
- **common: the command-line part of the parser builder has a header of its own,
  `common/GCommandLineParser.hpp`** (source-breaking for programs that register command-line
  options). It holds the command-line proxies (`GCLParsableI` and its two derived classes) and
  Boost.ProgramOptions; `GParserBuilder.hpp`, which holds the configuration files, no longer
  brings in Boost.ProgramOptions, nor the whole of Boost.JSON. A program that calls `registerCLParameter()`, `registerCLFlag()` or
  `registerCLRepeatableParameter()` includes `common/GCommandLineParser.hpp`; without it the
  compiler reports an incomplete `GCLParsableI` (or the linker a missing
  `registerCLRepeatableParameter()`). `courtier/GLauncherT.hpp` includes it, so a program whose
  options are registered through the launcher needs nothing new. `GLogger.hpp` no longer includes
  eight standard headers that it did not use; a file that relied on them includes them itself.
- **common: the configuration facet is a class of its own, `GConfigurableI`**
  (`common/GConfigurableI.hpp`), a public base of `GCommonInterfaceT`. It holds
  `addConfigurationOptions()`, `writeConfigFile()`, `readConfigFile()` and the hook
  `addConfigurationOptions_()`, with the same signatures and behaviour as before; a class that
  overrides the hook changes nothing. Its header only names `GParserBuilder`, so
  `GCommonInterfaceT.hpp` (and with it `GGenome.hpp`) no longer includes `common/GParserBuilder.hpp`
  (source-breaking): a file that registers options or uses the parser builder otherwise, and got
  it only through `GCommonInterfaceT.hpp` or `GGenome.hpp`, includes `common/GParserBuilder.hpp`
  itself. A factory header (`GFactoryT.hpp`, `geneva/GOptimizer.hpp`) still brings it in.
- **common: `condnotset()` was removed.** It raised an error when a function was called although a
  compile-time switch was not set; its callers left with the self-test mechanism.
- **common, geneva: what the collection had built for itself and the standard library offers is
  gone** (source-breaking); the standard facility takes its place:

  | Before | Now |
  |---|---|
  | `Gem::Common::assignVecConst(v, c)` | `std::ranges::fill(v, c)` |
  | `common/GTupleIO.hpp`: `g_to_string()`, `operator<<` for a `std::tuple` | `std::format("{}", t)` |
  | `Gem::Common::tribool`, `indeterminate()` | `std::optional<bool>` (no value: indeterminate) |
  | `time_point_to_milliseconds(tp)` | `std::chrono::duration_cast<std::chrono::milliseconds>(tp.time_since_epoch()).count()` |
  | `milliseconds_to_time_point(ms)` | `clock::time_point(std::chrono::milliseconds(ms))` |
  | `double getQualityThreshold(bool &has_quality_threshold)` | `settings().quality_threshold`, a `std::optional<double>` (no value: no threshold) |
  | `std::string getTerminationFile(bool &terminate_on_file_modification)` | `settings().termination_file`, a `std::optional<std::filesystem::path>` (no value: no file) |
  | `bool GGenomeFixedSizePriorityQueue::allClean(std::size_t &pos)` | `std::optional<std::size_t> firstDirtyPosition()` (no value: all clean) |
- **common: `getMinMax()` answers a vector of one element.** Its one element (for a vector of
  tuples, its one entry) is both the minimum and the maximum; before, a vector of fewer than two
  elements was refused with a `gem_exception`. An empty vector is still refused.
- **common: the module loader's messages say "module".** A module refused for its toolchain is
  reported as `compiler family: module=GNU, this program=Clang` (was `plugin=`), and a refused
  module ABI names "the names of the contribution kinds" (was "the contribution-kind numbering").
  The gates run after the shared object is loaded, so a refused module's static initializers have
  run and it stays mapped: a program ends after a refused module rather than going on.
- **common: the keyed stores use one vocabulary, stated as the concept `KeyedStore`**
  (`common/concurrency/GStoreCommon.hpp`: `contains()`, `get(key, out)`, `set()`, `size()`,
  `empty()`), which `GThreadSafeKeyedStoreT`, `GGlobalOptionsT` (and with it `GProviderStoreT`)
  and `GContentAddressedStoreT` assert. *Migration* (source-breaking, no aliases):
  `GGlobalOptionsT`: `exists()` → `contains()`, `getContentSnapshot()` → `values()`,
  `getKeyVector(out)` → `out = keys()`, `getContentVector(out)` → `out = values()`, the throwing
  `get(key)` → `at(key)` (the out-parameter `get(key, out)` stays and is now `const`);
  `GContentAddressedStoreT` (and courtier's `GWireBlobRegistry`): `has()` → `contains()`,
  `tryGet()` → `get()`, `put()` → `set()`; it gained `empty()` (blobs only).
- **weft: numbers in little-endian byte order are public, `weft/GByteOrder.hpp`.**
  `Gem::Weft::appendLittleEndian(buffer, value)` appends an integer (a signed one as its
  two's-complement bits) or a `float` / `double` to a `std::string` in little-endian order at its
  natural width; `Gem::Weft::readLittleEndian<T>(bytes)` reads one back from the first bytes of a
  `std::string_view` and throws `GWeftException` if there are too few. The binary archive writes
  its numbers with them, and so do courtier's frame length and dietrich's `.npz` writer. The
  numbers of a `.npy` member are now little-endian on every host, as its `<f8` / `<i4` header
  says; they were written in the byte order of the machine.
- **weft: a codec may write and read a vector of numbers in one step (`put_array` / `get_array`).**
  A `std::vector` of an arithmetic type other than `bool` is handed to the codec whole: the saving
  base `GOArchiveT` calls `put_array(std::span<const T>)`, the loading base `GIArchiveT` calls
  `get_array(std::vector<T, A>&)`. Both bases supply a default that walks the elements through the
  scalar hooks as before, so a codec of a user keeps working unchanged and writes the same stream.
  The binary codec appends and copies the bytes in one step where a number is stored as its own
  bytes (integers, `float`, `double` on a little-endian host; the stream is unchanged), and checks
  that the input holds a forged count's elements before it allocates; the JSON codec builds the
  array in one piece. A round trip of a `std::vector<double>` of 512 elements through the binary
  codec takes 76 ns instead of 1.9 us. *Migration*: none; a codec may offer both hooks for speed.
- **weft: `Gem::Weft::version()` returns `std::string_view`** (`weft/GWeft.hpp`), a view of the
  version literal stamped in at build time, valid for the whole run of the program. *Migration*
  (source-breaking where a `std::string` is needed): `std::string{Gem::Weft::version()}`.
- **weft: one registry per hierarchy, entered only through `GEM_REGISTER_ARCHIVABLE` /
  `registerArchivable<T>(tag)`.** Its entry holds a type's tag, factory and serialize thunks, so
  every registered type is archivable and there is nothing left to cross-check: `GEM_REGISTER_TYPE`,
  `GPolymorphicRegistryT::reg()`, `GArchivePointerDispatchT` and `archiveRegistrationGaps()`,
  `archiveRegisteredHierarchyCount()`, `verifyArchiveRegistrations()` are removed, and with them
  the start-up line "GArchive registration self-check passed". *Migration*: register a type with
  `GEM_REGISTER_ARCHIVABLE(T)` (it needs a `serialize`); a private default constructor is reached
  when the class befriends `Gem::Weft::GAccess`; drop calls of the check functions.
- **dietrich: `Gem::Dietrich::defaultRole(PlotKind)` returns `std::string_view`**
  (`dietrich/plotting/GPlotSpec.hpp`), a view of a literal, valid for the whole run of the
  program. *Migration* (source-breaking where a `std::string` is initialized from it):
  `std::string{defaultRole(kind)}`; an assignment to a `std::string` compiles unchanged.
- **courtier: two constructors take their arguments as they use them.** `GMPIConsumerT` takes
  the MPI environment as `std::shared_ptr<GMPIEnvironment> const &` (it only reads it), and
  `GMqttPeer` takes its I/O executor by value and moves it. Both are source-compatible for
  callers.
- **common: signatures that copied less than they said.** `g_convert_and_compare()` and the
  reference form of `GParserBuilder::registerFileParameter()` take their `std::shared_ptr` /
  default value by `const &`; the constructors of `GManipulator` and `GLogStreamer` take their
  string by value and move it; `GLogStreamer`'s move assignment is `noexcept`;
  `configEmissionRequested()` takes `char *const *argv`. `byValueExpectationName()` returns
  `std::string_view`, and `valueViolation()` takes the expectation's name as one. *Migration*
  (source-breaking only for an overrider of `GFactoryT::load()` and where a `std::string` is
  needed from `byValueExpectationName()`): change the overrider's parameter;
  `std::string{byValueExpectationName(e)}`.
- **common: the doubling pause of a repeated wait is one type, `GBackoff`**
  (`common/concurrency/GBackoff.hpp`, `Gem::Common::Concurrency`). `GBackoff{min, max}` gives with
  `next()` the pauses min, 2·min, ... up to max, and starts at min again after `reset()`; its
  constructor (and the static `check(min, max)`) refuses a pair unless 0 < min <= max. A value
  type without a lock: each user owns its own. courtier's MPI polls, the peer client's reconnect
  pause and the MQTT listener's pause use it. *Migration* (source-breaking):
  `Gem::Courtier::checkPollPauses(min, max)` is removed; call
  `Gem::Common::Concurrency::GBackoff::check(min, max)`.
- **common: a 128-bit content id and its hasher, `GContentId128` and `GContentHasher128`**
  (`common/concurrency/GContentId.hpp`, `Gem::Common::Concurrency`), the key a
  `GContentAddressedStoreT` needs. `GContentId128` is two words `hi` and `lo`, ordered by `hi`
  then `lo`, with `std::hash`; `GContentHasher128` builds one with `absorb(byte)`, `value<T>(v)`
  (a trivially copyable value's bytes), `string(s)` (length first) and `id()`. courtier's
  `GWireBlobId` and geneva's `Genome::LayoutId` are now aliases of `GContentId128`; a layout's id
  is the one it was before, and the wire still names the words `blob_id_hi` and `blob_id_lo`.
  *Migration* (source-breaking): `GWireBlobId` was a `std::array<std::uint64_t, 2>` -- `id[0]`
  is `id.hi`, `id[1]` is `id.lo`; `GWireBlobIdHash` is removed (`std::hash<GWireBlobId>` serves).
- **common: time is measured on one steady stopwatch, `GStopwatch` and `GTimeLimit`**
  (`common/GStopwatch.hpp`, `Gem::Common`). `GStopwatch` reads `std::chrono::steady_clock`:
  `elapsed()`, `elapsedSeconds()`, `restart()`. `GTimeLimit{limit}` is a stopwatch and a limit
  (zero or less means none): `expired()`, `remaining()`, `deadline()` (the point in time it ends
  at, for a wait), `elapsed()`, `limit()`, `setLimit()` (keeps the start) and `restart()`. An algorithm's
  `max_duration` and `min_duration`, a client's `--max_client_duration` and the time limit of
  `runExternalCommand()` use it; the first two were measured on the system clock, so a step of the system time
  ended a run early or let it run on. As before, the limit of an algorithm counts from the start of
  `optimize()`, also when a run resumes from a checkpoint. A `max_duration` below `min_duration` is refused by
  the settings' check(); `00:00:00` means no limit.
- **common: small types and functions that several libraries wrote for themselves.**
  `GScopeExitT` (`common/GScopeExitT.hpp`): runs a callable when its scope is left, also by an
  exception, unless `release()` was called; an exception of the callable is logged as a warning,
  not thrown; move-only. `GClassicStream`
  (`common/GClassicStream.hpp`): a `std::ostringstream` in the classic locale with the full
  precision of a double, for text another program reads back. `typeName<T>()`,
  `typeName(std::type_info)` and `typeName(const char *mangled)` (`common/GTypeToStringT.hpp`): the
  readable name of a type for a message. `programDirectory()` and `directoryOf(address)`
  (`common/GModuleLoader.hpp`): the directory of the running program and of the library an address
  lies in. `splitFields()` (`common/GCommonHelperFunctions.hpp`): `splitString()` with the empty
  fields kept, by position. `evenlySpaced<T>(n, lower, upper)`
  (`common/GCommonMathHelperFunctionsT.hpp`): n values from lower to upper, both ends included.
  `GTypeToStringT<T>::value()` now returns `typeName<T>()` for a type without a
  specialization (it returned `"unknown"`); its short names for the common types and a user's
  specialization stay. Messages that named a type by its mangled name (`g_ptr_conversion()`,
  `clone<T>()`, the standard tests) name it readably.
- **common: one mutable process-global slot, `GMutableCellT<T>`**
  (`common/concurrency/GMutableCellT.hpp`, `Gem::Common::Concurrency`): `get()`, `set()`,
  `getOrSet(factory)` and `clear()` under one mutex, for a handle that is empty by default (a
  `std::shared_ptr`, a `std::optional`; concept `NullableHandle`). It is the third store shape
  beside `GProviderStoreT` and `GLoadOnceCellT`. courtier's `GConsumerRegistryT` and geneva's
  `GFaultInjectorRegistry` hold their object in it; the fault injector's registry is now safe to
  use from any thread. *Migration* (source-breaking): `GFaultInjectorRegistry::get()` returns a
  `std::shared_ptr<GFaultInjector>` (it returned a raw pointer, which a concurrent `clear()` or
  `set()` could leave dangling).
- **common: the by-value storage is named for what it does** (source-breaking, no aliases):
  `PodStorage` is `ValueStorage`, `GPodContainerT` is `GValueContainerT` and
  `GPodFixedSizePriorityQueueT` is `GValueFixedSizePriorityQueueT`. Their elements are held by
  value and need only be `std::copyable`, not plain old data; their behaviour is unchanged.
- **common: `compare()` follows a smart pointer to any type with a `compare()` member.** A type
  with a member `x.compare(y, expectation, limit)` (concept `ComparedThroughMember`; the types of
  the common interface among them) is compared through that member, also behind a
  `std::shared_ptr` / `std::unique_ptr` and inside a container; before, such a pointer was
  compared by its address unless the type had the common interface. The null rules are those of
  the common interface's pointers. geneva's `networkData::compare()` therefore checks the
  contents of its training sets (it checked their number), and `trainingSet::compare()` finds sets
  of different sizes unequal (it read past the end of the shorter one).
- **geneva: parameters follow clang-tidy's value/reference rules.**
  `GEvolutionaryAlgorithmPostOptimizer` takes its string by value (and moves it);
  `GSwarmAlgorithm::pruneVelocity()` is `const`. The constructor `GLineFitIndividual(data_points)`
  is `explicit`. *Migration*: calls compile unchanged, except an implicit conversion to
  `GLineFitIndividual` (write the constructor call).
- **Geneva's examples are ordered by topic.** `libs/geneva/examples/` holds `01-getting-started` to
  `07-without-goptimizer` (the algorithms driven without GOptimizer, `direct-ea`, `direct-gsa`,
  `direct-swarm`), the example directories have names without numbers (`14_GCUDAWorker` is
  `05-gpu/cuda-worker`), and `libs/geneva/examples/README` maps them; program names are unchanged.

- **One name per thing before the API is frozen** (source-breaking). Each old name has exactly one
  new one, or is gone:

  | old | new |
  |---|---|
  | `GOptimizer::operator&(alg)`, `operator&(mnemonic)` | `addAlgorithm(alg)`, `addAlgorithm(mnemonic)` (`go & "ea" & "cgd"` is two calls) |
  | `GOptimizer::setAlgorithmChain({...})`, `getAlgorithmChain()` | one `addAlgorithm(mnemonic)` per entry, in the order of the chain |
  | `GOptimizer::registerFaultInjector(injector)` (a test hook) | `GFaultInjectorRegistry::set(injector)`, `clear()` |
  | `duplicationScheme::DEFAULTDUPLICATIONSCHEME` (its key is `parent_choice` now) | `ParentChoice::RANDOM`, which it meant and which is the default now |
  | `OA::GAdaptionConfigBase`, `OA::GEAAdaptionConfig` (an empty derived class) | `OA::GAdaptionConfig`, one class |
  | `OA::makeAdaptionConfig<config_type>(genome)` | `OA::makeAdaptionConfig(genome)`, returning a `GAdaptionConfig` |
  | `GGenome::getVarVal<T>(idx)` | `parameterValues<T>()[idx]` (read the vector once for several values) |
  | the `bool` constants `MAXIMIZE`, `MINIMIZE`, `DEFAULTMAXMODE` | `MaxMode::MAXIMIZE`, `MaxMode::MINIMIZE` (the default) |
  | `GGenome(n)` / `GGenomeT(n)` (the number of criteria), `GGenome::setNStoredResults(n)` | `setNumberOfResults(n)`, one way; a floating-point number does not compile |
  | `GGenome::getNStoredResults()` | `numberOfResults()` |
  | courtier's `GTypedProcessableT::getNStoredResults()`, `setNStoredResults(n)`, `setNStoredResults(n, value)` | `numberOfResults()`, `setNumberOfResults(n)`, `setNumberOfResults(n, value)`; GGenome inherits them (one name for the number of results in both libraries) |
  | `registerPluggableOM(m)`, `resetPluggableOM()` (GOptimizer, the algorithms, their factories, `GCollectiveMonitor`, whose reset was `resetPluggbleOM()`) | `registerMonitor(m)`, `resetMonitors()` |
  | `hasOptimizationMonitors()` (GOptimizer, `GCollectiveMonitor`), `hasPluggableOptimizationMonitors()` (the algorithms) | `hasMonitors()` |
  | "plugin": the key `individual_plugin_path`, the headers `geneva/genome/GIndividualPlugin.hpp`, `geneva/oa/GOAPlugin.hpp`, `geneva/GMarshallerPlugin.hpp`, `courtier/GConsumerPlugin.hpp`, the keyword `PLUGIN` of `GENEVA_DECLARE_INDIVIDUAL()`, the glue sources `*Plugin.cpp` | "module": `individual_module_path`, `GIndividualModule.hpp`, `GOAModule.hpp`, `GMarshallerModule.hpp`, `GConsumerModule.hpp`, `MODULE`, `*Module.cpp` |
  | the long options in camelCase or with hyphens: `--showAll`, `--update-configs`, `--ignore-unknown-keys`, `--waitForClients`, `--clientWaitLimit`, `--recordDir`, `--nWorkerThreads`, `--optimizationAlgorithms`, the consumers' `--beast_serializationMode`, `--beast_listenAddress`, `--beast_nListenerThreads`, `--beast_prefetchDepth`, ... (`mqtt_`, `mpi_` alike; they are keys of the files as well), and the options of the examples, benchmarks and test programs | snake_case: `--show_all`, `--update_configs`, `--ignore_unknown_keys`, `--wait_for_clients`, `--client_wait_limit`, `--record_dir`, `--n_threads`, `--optimization_algorithms`, `--serialization_mode`, `--websocket_listen_address`, `--prefetch_depth`, ...; an option that is a key has the key's name; the short forms `-a -c -i -m -f -h` stay |
  | the keys `useDiagonalCMA`, `initialSigma` of sep-CMA-ES | `use_diagonal_cma`, `initial_sigma` |
  | key `n_adaption_threads`, member `n_threads` | `n_adaption_threads` (key and member) |
  | keys `touched_termination/termination_file`, `touched_termination/touched_termination_active` | `termination_file` (null: none; set, it acts), no switch |
  | key `individual_update_stall_counter_threshold` | `stall_counter_threshold` (as the member) |
  | member `n_recordbest_global_individuals` | `n_record_best_individuals` (as the key) |
  | member `cp_remove` | `cp_overwrite` (as the key) |
  | key `cp_ser_mode` | `cp_serialization_mode` (as the member) |
  | keys `quality_termination/threshold`, `quality_termination/threshold_active` | `quality_threshold` (null: none; set, it acts), no switch |
  | key `sorting_method` | `sorting_mode` (as the member) |
  | key `maxmode` | `max_mode` (as the member) |
  | the `get` of a property: `getIteration()`, `getNThreads()`, `getPort()`, `getMnemonic()`, `getName()` ... (193 accessors) | the name alone: `iteration()`, `nThreads()`, `port()`, `mnemonic()`, `name()`; a bool property with a setter reads by the setter's word; `get` stays where the call computes, draws, hands over or copies (`getBestGlobalIndividual()`); `getNProducerThreads()`, `setNProducerThreads()` and `GOptimizationDescription::nProducerThreads()` are `nRandomNumberThreads()`, `setNRandomNumberThreads()`, and `GGenome::getPolicy()`, `setPolicy()` are `policy()`, `setPolicy()` (the one policy every candidate shares; the protected reference overloads of `policy()` are gone) |
  | `MPIConsumerConfig::n_handler_threads` | `n_server_threads` (as the key, the option and the members of the other networked consumers) |
  | enumeration types in lower case (`sortOrder`, `serializationMode`, `plotKind`, ...), enumerators such as `LOWERISBETTER`, `GEM_BINARY`, `MUPLUSNU_SINGLEEVAL`, `Dim1`, and name table strings such as `scatter`, `graph_2d`, `cuda`, `around_start` | CamelCase types, `UPPER_CASE` enumerators with separated words and without the type's name (`SortOrder::LOWER_IS_BETTER`, `SerializationMode::BINARY`, `SortingMode::MU_PLUS_NU_SINGLE`); the strings of a name table are the C++ names (`SCATTER`, `GRAPH_2D`, `CUDA`, `AROUND_START`); `SortingMode`, `ParentChoice` and `UpdateRule` are in `OptimizationAlgorithms`; `consumerType::LAST` is gone |
  | the constants `DEFAULTSIGMA`, `GCONSUMERDEFAULTPORT`, `DEFAULTPOPULATIONSIZE`, ... | a default is the number in its settings struct, a constant with one use is written at its use, the others are `inline constexpr` with separated words and no library letter (`CONSUMER_DEFAULT_PORT`); the general population size is `OA::DEFAULT_POPULATION_SIZE` |
  | `gem_exception`, `GGPUEvaluableI`, `GGPUDeviceBackendI` | `GException`, `GGPUEvaluableIT`, `GGPUDeviceBackendIT` (the headers follow) |
  | every `class` without a G (test, example and benchmark classes too), class templates without a T, and the names that carried a "frozen public name" marker: `g_error_streamer`, `g_ptr_conversion`, `identity`, `ea_tunable`, weft's `nvp`, `make_nvp`, `access`, hap's `g_normal_distribution` | `GErrorStreamer`, `ptrConversion`, `Identity`, `EaTunable`, `Nvp`, `makeNvp`, `GAccess`, `GNormalDistributionT`; public members of settings structs are snake_case; clang-tidy checks the G, the tests `ClassTemplatesEndInT` and `EnumeratorsNotRepeatingType` the rest |
  | member `error_up` of conjugate gradient descent | `error_definition` of the error estimation (`errors`, as the key) |
  | `max_iteration`, `min_iteration`, `max_stall_iteration`, `report_iteration` (keys and members) | `max_iterations`, `min_iterations`, `max_stall_iterations`, `report_interval` |
  | member `default_population_size` of the settings of evolutionary algorithms and the parameter scan | `population_size` (the keys `population/size` and the scan's `size` stay) |
  | the swarm's group `swarm_size` with `n_neighborhoods` and `n_neighborhood_members`; member `default_n_neighborhood_members` | the group `neighborhoods` with `count` and `members`; member `n_neighborhood_members` (spso2011 keeps its number `swarm_size`) |

- **Cross-over happens in place.** `GGenome::crossOverInPlace(other)` (new) lets a genome take the tail
  of each value channel of `other`; the algorithms fill a child slot from the best parent and cross it
  there. `crossOverWith(other)` stays and returns a crossed copy, but is no longer virtual: a problem
  that customized cross-over overrides `crossOverInPlace()`, which serves both.
- **The swarm registers a personal best without cloning it.**
  `GSwarmAlgorithm_PersonalityTraits::registerPersonalBest()` takes `const GGenome &` (was
  `const std::shared_ptr<GGenome> &`) and loads the individual into the stored best in place; the
  caller keeps it. A caller that passed a clone passes the individual: `registerPersonalBest(*p)`.
- **What the API freeze covers is cleaned up first** (source-breaking):
  - The enumerators `EVALUATIONPOLICY_LAST`, `DUPLICATIONSCHEME_LAST`, `INFOMODE_LAST`,
    `SORTINGMODE_LAST` and `UPDATERULE_LAST` are gone: aliases of the last value, used nowhere.
  - `makeAdaptionConfig()`, `defaultAdaptionConfig()`, `GStandaloneAdaptor` and the adaption
    functions of `geneva/oa/GAdaption.hpp` name the genome `Genome::GGenome`, not
    `Detail::GGenome` (the same type).
- **Reading and writing a genome: one name per thing** (source-breaking):

  | Before | Now |
  |---|---|
  | `activityMode::ALLPARAMETERS` / `ACTIVEONLY` / `INACTIVEONLY` / `DEFAULTACTIVITYMODE` | `ActivityMode::ALL` / `ADAPTED` / `FIXED` (the default `ALL`; passed by value) |
  | builder `.adaptionMode(adaptionMode::NEVER)` | `.fixed()` (`.adaptionMode()` stays on the adaption configuration) |
  | builder `.perimeter(lo, hi)` | `.initRange(lo, hi)` |
  | `randomInit(activityMode::ALLPARAMETERS)` | `randomInit(ActivityMode::ALL)`; `randomInit()` draws the adapted parameters only, so that a `fixed()` one keeps its value |
  | `parameters<T, N>()` | `parameterValues<T, N>()` (throws a `gem_exception` naming N and the size on a mismatch) |
  | `assignValueVector<T>(vec)` | `setParameterValues<T>(values)` (a `std::span`; for bool the `std::vector<bool>`) |
  | `assignFPValueVector(vec)` / `assignFPValueVectorInternal(vec)` | `setFpParameterValues(values)` / `setInternalFpValues(values)` |
  | `internalFPValues()` / `countFPParameters()` | `internalFpValues()` / `countFpParameters()` |
  | `boundaries<T>(lower, upper)` / `boundariesFP(lower, upper)` | `bounds<T>()` / `fpBounds()`: one `std::optional<Genome::Bounds<T>>` per parameter, empty for one without bounds (no more type limits for it); none for bool |
  | `copyParameterValuesTo(ptr)` | `copyParameterValuesTo(std::span(ptr, n))`, refused when too short |
  | -- | `parameterValues<T>("label")`: the values of the parameters of a label |
  | `getFitnessTuple(id)`, `std::get<G_RAW_FITNESS>(...)` | `fitness(criterion)`, a `Gem::Geneva::Fitness{raw, transformed}` (`auto [raw, transformed] = ...` keeps working); `G_RAW_FITNESS` / `G_TRANSFORMED_FITNESS` are gone |
  | `raw_fitness(i)` / `transformed_fitness(i)` / `raw_fitness_vec()` / `transformed_fitness_vec()` | `rawFitness(i)` / `transformedFitness(i)` / `rawFitnesses()` / `transformedFitnesses()` (one index type, `std::size_t`) |
  | `getBestKnownPrimaryFitness()` / `getBestCurrentPrimaryFitness()` and an algorithm's `cycleLogic_()` return `std::tuple<double, double>` | `bestGlobalFitness()` / `bestIterationFitness()` and `cycleLogic_()` return `Fitness` |
  | `constraintsFulfilled()` / `getValidityLevel()` | `isFeasible()` / `invalidity()` (what the last evaluation stored) |
  | `fulfillsConstraints(double &level)` | `double checkConstraints()` (the level of the current values, not stored; feasible when <= 1) |
  | `isInValid()` | `not isValid()`; `isValid()` means "processed and feasible" |

  A parameter without a start value (`.init()`) starts in the middle of its init range, not at its
  lower end (behaviour change: an individual given as a seed no longer sits in a corner). Every
  individual `GFunctionIndividualFactory` produces starts at random values within its init range,
  not at the middle, which is the optimum of most benchmark functions.
  - The handles are made only by what hands them out: the constructors of `Genome::GParameterHandleT`
    (the add calls of `GGenomeBuilder`), `OA::GGroupConfigHandleT` and `OA::GGroupSelectionHandle`
    (`groupDouble()` etc. and `forLabel()` of `GAdaptionConfig`) are private, so the freeze does not
    take in the layout types they were made of. The member type `adfp` of both handle templates is
    gone.
  - `GAdaptionConfig` holds authoring and reading only. What an adapting algorithm does with the
    configuration it adopts left the class: `installInto()`, `resolveAutomaticRates()`,
    `suppressPerGroupSigmaSelfAdaption()`, `checkActiveGroupsHaveAdaptors()` and the struct
    `AdaptionRateCounts` are internal to the library (a call of `suppressPerGroupSigmaSelfAdaption()`
    set every rate to 0 without a word); `adaptedDimension()` and `scaledSelfAdaptionRate()` are
    private. `applyScaledSelfAdaptionRate(c)`, which writes the scaled rates as given numbers,
    stays. `GStandaloneAdaptor` seeds its own state as before.
  - The calls of an algorithm's run loop are private: `checkpoint()`, `informationUpdate()`,
    `addCleanStoredBests()` and `retainIntegrableLateReturns()`; a program
    or a monitor that called them ran the monitors or wrote a checkpoint out of turn.
    `getNProcessableItems()` and its hook `getNProcessableItems_()` are gone: nothing asked them (an
    algorithm of your own drops its override).
    `cp_mnemonic_fits()` is the private `checkpointFits()`, which GOptimizer asks.
  - **The algorithms are no containers of individuals**, as `GOptimizer` before them: the base
    `GOptimizationAlgorithmBase` no longer derives from `Gem::Common::GUniquePtrContainerT<GGenome>`
    and holds its population in a private member. Public remain `push_back(std::unique_ptr<GGenome>)`
    (a null pointer is refused), `size()`, `empty()`, `clear()` and the read-only `begin()` / `end()`
    a monitor iterates with; an algorithm reaches its population through the protected
    `population()`. `alg[0]`, `at()`, `resize_clone()`, `crossOver()` and the other container
    calls are gone; *migration*: read the results with `getBest...()`, add a clone with
    `push_back(ind.clone())` instead of a `std::shared_ptr`.
  - The list of the public members that a program names (`docs/api-surface/members.txt`) takes in
    the monitors (`OA::GMonitorBase` and the monitors of Geneva), the constraint classes
    `Genome::GConstraint` and `Genome::GConstraintCombiner` and courtier's `GLauncherT`, with the
    enumerations `InfoMode` and `ConstraintCombinerPolicy`.
  - Three more generated lists in `docs/api-surface/`: `genome-this.txt` (every member a class derived from
    `GGenomeT` sees on `this->`; the test `GenomeThisMembersCapped` lets its count only fall),
    `who-calls-what.md` (the members by the role of the user who calls them), and the `@code` examples of
    the class comments of `GGenomeT`, `GIndividualFactoryT` and `GSettings` are compiled (`class_comments.cpp`).
  - `docs/api-surface/build-interface.txt` also lists the settings of the build driver's configuration file
    (`scripts/genevaConfig.gcfg`), so that a renamed, added or removed setting turns `ApiSurfaceUnchanged` red.
- **Names that were wrong** (source-breaking; a checkpoint that holds a monitor under its old name
  does not load):

  | Before | Now |
  |---|---|
  | `OA::GBasePluggableOM`, header `geneva/oa/GBasePluggableOM.hpp` | `OA::GMonitorBase`, `geneva/oa/GMonitorBase.hpp` |
  | hook `informationFunction_(infoMode, const GOptimizationAlgorithmBase *)`, public `informationFunction()` | `observe_(InfoMode when, const GOptimizationAlgorithmBase &algorithm)`, public `observe()` |
  | `infoMode::INFOINIT` / `INFOPROCESSING` / `INFOEND` | `InfoMode::INIT` / `ITERATION` / `END` |
  | `GNAdpationsLogger`, `GAllSolutionFileLogger`, `GProcessingTimesLogger` | `GNAdaptionsMonitor`, `GAllSolutionsMonitor`, `GProcessingTimesMonitor` |
  | `GProgressPlotterT` / `GProgressPlotter`, `GAdaptorPropertyLoggerT` / `GAdaptorPropertyLogger` | `GProgressPlotMonitor`, `GAdaptorPropertyMonitor` (neither a template any more; see the monitors in section 9) |
  | `GAllSolutionsMonitor`: `setBoundaries(v)`, `getBoundaries()`, `boundariesActive()`, `setBoundariesInactive()` | `setFitnessThresholds(std::optional<std::vector<double>>)` (null: every solution), `fitnessThresholds()` |
  | `GAllSolutionsMonitor`: `setUseTrueFitness()` / `getUseTrueFitness()`, `setPrintInitial()` / `getPrintInitial()` | `setUseRawFitness()` / `usesRawFitness()`, `setRecordInitial()` / `recordsInitial()` |
  | `setCanvasDimensions(std::tuple)` of the plotting monitors | `setCanvasDimensions(x, y)` only |
  | `Genome::ParamHandle`, `OA::GroupConfigHandle`, `OA::StandaloneAdapter` | `Genome::GParameterHandleT`, `OA::GGroupConfigHandleT`, `OA::GStandaloneAdaptor` (classes with behaviour carry G, CODING-STYLE 4.3) |
  | `Genome::GIndividualFactory<T>`, header `geneva/genome/GIndividualFactory.hpp` | `Genome::GIndividualFactoryT<T>`, `geneva/genome/GIndividualFactoryT.hpp` (a template ends in T) |
  | `groupInt32(i).intGauss({...})`, `forLabel(l).intGauss({...})` | `int32Gauss({...})` |
  | `Genome::GenomeData` with the public members `dv`, `fv`, `iv`, `bv` (bytes) and `layout` | `Genome::GGenomeData`, written only by the builder; read with `doubles()`, `floats()`, `int32s()`, `bools()` (a `std::vector<bool>`) and `layout()` |
  | an algorithm's `getDefaultPopulationSize()`, the protected `setDefaultPopulationSize()` and the hook `defaultPopulationSize_()` | `configuredPopulationSize()`, `setConfiguredPopulationSize()`, `configuredPopulationSize_()` |
  | an algorithm's `getPopulationSize()` | `size()` |
  | the deleted constructors `GGenome(float)` / `GGenome(double)` | gone (they guarded a constructor that no longer exists) |
  | `GOptimizer::optimize(offset)` (an offset that shifted every iteration number of the run) | `optimize()`; an algorithm keeps `optimize(offset)` beside `optimize()`, for a chain and a resumed run; the hook of `GOptimizerIT` is `optimize_()` |
  | `Gem::Geneva::GOABase` (an alias in GOptimizer's header) | `OA::GOptimizationAlgorithmBase` |
  | the include directory `geneva/Interface/` | `geneva/interface/`, beside `genome/`, `oa/`, `individuals/` |
  | `GFactoryT::operator()()` | `get()` (one way to produce) |
  | `GFactoryT::clone()` threw in the base for a factory that did not override it | pure virtual: every concrete factory supplies it, so an uncloneable factory fails to compile where it is made |
  | `GFactoryT::getConfigFileName()` / `getConfigFilePath()`, `setConfigFile(std::string)` | `configFile()` (a `const std::filesystem::path &`), `setConfigFile(std::filesystem::path)` |
  | the factory hook `postProcess_(std::unique_ptr<prod_type> &)` | `configureProduct_(...)`, apart from the post-processor that runs after an evaluation (`registerPostProcessor()`); `GGenomeFactory`'s `pre_processor_` / `post_processor_` are private |
  | a settings struct's `static auto settings()` (its description; `settings()` of an algorithm or an individual is the values) | `static auto keys()` |
  | `GSettingT::registerFile()` / `registerCL()` / `merge()` / `serialize()`, `isEssential()` | private (the functions of `GSettings.hpp` reach them); `isSecondary()` |
- **What the library copies is taken by reference; paths are paths** (source-breaking):

  | Before | Now |
  |---|---|
  | `OA::makeAdaptionConfig(genome)`, `OA::defaultAdaptionConfig(genome)`, `GAdaptionRules::resolve(genome)` return `std::shared_ptr<GAdaptionConfig>` | they return a `GAdaptionConfig`; `cfg.groupDouble(0).gauss({...})` |
  | `setAdaptionConfig(std::shared_ptr<GAdaptionConfig>)` (the object was copied when the run started; a null pointer cleared it) | `setAdaptionConfig(const GAdaptionConfig &)`, copied at the call; `setAdaptionRules(nullptr)` clears both |
  | `OA::GStandaloneAdaptor(genome, std::shared_ptr<GAdaptionConfig>)` | `OA::GStandaloneAdaptor(genome, GAdaptionConfig)` (a copy) |
  | `addConstraint(std::shared_ptr<GConstraint>)` of `GGenome`, `GProblemPolicy` and `GConstraintCombiner` (a null pointer threw) | `addConstraint(const GConstraint &)`, cloned: `p->addConstraint(GSphereConstraint(3.))` |
  | `GGenomeFactory::registerPreProcessor()` / `registerPostProcessor()` with a `std::shared_ptr` (kept, and cloned into each product) | with a `const GSerializableFunctionObjectT<GGenome> &`, cloned at the call |
  | an algorithm's `individual_cast<T>(pos)`, a `std::shared_ptr<T>` that owned nothing | `individualAs<T>(pos)`, a `const T &`, valid until the population changes |
  | `GGenome::isGoodEnough()` not `const` | `const` |
  | `GGenome::evaluate()` not `const`: it could change the individual it evaluated, also flag an error with `force_set_error()` | `std::vector<double> evaluate() const override`: add `const`; a member it writes that is no part of the individual (a cache, a counter) is `mutable`; a failed evaluation throws |
  | `GGenome::sumCombiner()`, `fabsSumCombiner()`, `squaredSumCombiner()`, `weighedSquaredSumCombiner()` (they read the fitness of the previous evaluation) | gone: `evaluate()` combines the values it computes itself |
  | `GGenome::setSettings(s)` | `ind.settings() = s;` and `ind.checkSettings()` |
  | an algorithm's `setSettings(s)` (EA, GSA, ACO, CGD, NM, PS, sepCMA, PSO, swarm) | `alg.settings() = s;` and `alg.checkSettings()` |
  | `std::string` / `std::optional<std::string>` for `cp_directory`, `termination_file`, `GOptimizationDescription::checkpointFile()`, and the files and directories of `GDelayIndividual`, `GLineFitIndividual` and `GMetaOptimizerProgramIndividual` | `std::filesystem::path` / `std::optional<std::filesystem::path>`; a settings struct, a configuration file and the command line take a path as its text, blanks included |
- **An object equals itself, and objects of different classes are not equal.** `x == x`, two containers
  that share an element, and `count()` or `find()` of an element of the container threw; objects of
  two classes compared through their common base threw in a debug build and read foreign memory in a
  release build. This holds for `==` and for the comparison of smart pointers and containers of them;
  `compare()` called on an object with itself still throws, to find a test that does so. A container of
  smart pointers has no `<=>` any more: it ordered the addresses, so that a copy differed from its
  original (`compare_base()` compares the objects).
- **`getDataCopy()` of a container copies an empty slot as an empty slot, `clone_at()` refuses one**;
  both crashed.
- **An object with one owner is passed as `std::unique_ptr`, one that is only looked at as a plain
  pointer** (source-breaking; a line that is forgotten does not compile, apart from two forms).
  A `std::shared_ptr` that is initialized directly from a function that now gives a plain pointer,
  `std::shared_ptr<T> p(go.contentCreator());`, compiles and deletes the object a second time: keep
  the plain pointer. `if(data.trainingSet(pos))` compiles as well: for a slot nobody filled it is
  false now (it was true), and a position past the end throws (it was false).

  | Before | Now |
  |---|---|
  | `ind->registerPreProcessor(std::make_shared<P>(...))`, `ind->registerPostProcessor(...)`: individuals given one object called it from several threads at once | `std::make_unique<P>(...)`: each individual owns its processor; several of them get `p.clone()` each |
  | `std::dynamic_pointer_cast<P>(ind->postProcessor())` | `dynamic_cast<const P *>(ind->postProcessor())`; also `preProcessor()` / `postProcessor()` of `GGenomeFactory` |
  | an algorithm of your own that overrides `std::shared_ptr<GPersonalityTraits> getPersonalityTraits_()`; one that returned a member gave all individuals the same traits, and every one of them counted as a parent | `std::unique_ptr<GPersonalityTraits> getPersonalityTraits_()`, a new object at each call; `setPersonality(std::unique_ptr<...>)` |
  | `GStreamOptions{.sinks = {std::make_shared<S>(), std::make_shared<U>()}}`; also the sinks of `GRecordLogTarget` and `GMonitorStream::declare()` | `.sinks = Record::sinkList(std::make_unique<S>(), std::make_unique<U>())`: a stream owns its sinks (one given to two streams was written from two threads at once) |
  | `recorder().addSink(name, std::make_shared<S>())` | `recorder().addSink(name, std::make_unique<S>())` |
  | `factory.registerMonitor(std::shared_ptr<GMonitorBase>)` of an algorithm factory: every algorithm got this object, but an algorithm with a settings file of its own (`-a "ea(settings=x.json)"`) a copy, so that yours saw nothing of the run | `factory.registerMonitor(const GMonitorBase &)`: every algorithm gets a clone. To read a monitor after the run, register it with GOptimizer or with the algorithm |
  | `GBatchConsumerT<Item, double>(std::make_shared<Marshaller>(), ...)` | `GBatchConsumerT<Item, double>(std::make_unique<Marshaller>(), ...)`: a consumer owns its marshaller |
  | `GNetworkData::addTrainingSet(std::shared_ptr<TrainingSet>, pos)` | `addTrainingSet(std::unique_ptr<TrainingSet>, pos)` |
  | `GNetworkData::trainingSet(pos)` returned `std::optional<std::shared_ptr<TrainingSet>>`, empty past the end | `const TrainingSet *`, `nullptr` for a slot nobody filled; `nTrainingSets()` is their number, a position past it is refused |
  | `GParentChildAlgorithm::parentIndividual<T>(i)` (it did not compile when called) | `individualAs<T>(i)` with `i < nParents()`: the parents are the first individuals |
  | `attachViewTo(std::vector<std::shared_ptr<D>> &)`, `filteredView<D>()` with `std::shared_ptr<D>` elements; for a container that owns by `std::unique_ptr` they owned nothing and dangled once it was gone | `attachViewTo(std::vector<D *> &)`, `filteredView<D>()` with `D *` elements (`const D *` for a const container); the container keeps the elements, whichever storage it has |
  | `Gem::Common::nonOwningShared(p)` | gone: pass `*p` or `p.get()` to a function that only looks at the object |
  | `sharedPtrToString(ptr, mode)`, `sharedPtrFromString<T>(text, mode)` returning a `std::shared_ptr<T>` | `objectToString(object, mode)`, `objectFromString<T>(text, mode)` returning a `std::unique_ptr<T>`; the text is the same |
  | `a.load(ptr)` with a `std::shared_ptr` or `std::unique_ptr` | `a.load(*ptr)` |
  | the containers' `count(ptr)`, `find(ptr)` with a `std::shared_ptr` | `count(object)`, `find(object)` |
  | the containers' `clone_at(i)` returning a `std::shared_ptr` | returns a `std::unique_ptr` |
  | `push_back(ptr)` of a container that owns by `std::unique_ptr`, with a `std::shared_ptr` (it stored a clone) | `push_back(ptr->clone())` |
  | `go.push_back(std::make_shared<P>())` | `go.push_back(std::make_unique<P>())`; an individual you keep: `go.push_back(p->clone())`. The run worked on copies before as well, so your object never held a result |
  | a provider's `std::shared_ptr<T> provide()`, an algorithm factory's `provide()`, `provideFrom()`, `provideWith()` | `std::unique_ptr<T>`, a new object at every call |
  | a factory's `std::shared_ptr<GFactoryT<T>> clone()`, `load(std::shared_ptr<GFactoryT<T>>)` | `std::unique_ptr<GFactoryT<T>> clone()`, `load(const GFactoryT<T> &)` |
  | `std::shared_ptr` from `readIndividualFile()`, `individualFromText()`, `crossOverWith()`, `GFunctionIndividual::buildConfigured()`, `GDelayIndividual::create()`, the `create...NetworkData()` of the neural network and `GNetworkData::clone()` | `std::unique_ptr`; `std::shared_ptr<T> p = f()` still compiles |
  | `go.contentCreator()`, an algorithm's `adaptionConfig()` returning a `std::shared_ptr` | a plain pointer, `nullptr` if there is none; the configuration of a run is replaced when the next one starts |
  | `GParserBuilder::file_at<T>(name)`, `GSwarmAlgorithmPersonalityTraits::personalBest()` returning a `std::shared_ptr` | a plain pointer, to look at |
  | `combineConstraints(std::span<const std::shared_ptr<GConstraint>>, ...)` | `combineConstraints(std::span<const std::unique_ptr<GConstraint>>, ...)` |
  | `checkIndividual<T>({.make_individual = f})`, `checkBatchParity<T>()`: `f` returns a `std::shared_ptr<T>`; a specialization of `makeTestObject<T>()` does too | `std::unique_ptr<T>` |
  | `GThreadGroup::create_thread()` returning a `std::shared_ptr<std::jthread>`, `add_thread(std::shared_ptr<std::jthread>)` | `create_thread()` returns a `std::jthread &` that the group owns; `add_thread(std::move(thread))`, which stays yours if the call throws. `join_all()` is called by one thread at a time; the text promised any thread before, but two calls at once joined a thread twice. The class was written anew and is under the Apache License 2.0 instead of the Boost Software License |
  | in an algorithm of your own: `makePersonalityTraits()`, `GAuxiliaryStore::personalityRef()`, `global_best_ptr_` and `neighborhood_bests_cnt_` of `GSwarmAlgorithm` with a `std::shared_ptr` | with a `std::unique_ptr` |
  | `adaption_config_` of `GParentChildAlgorithm`, a `std::shared_ptr<GAdaptionConfig>` | a `std::optional<GAdaptionConfig>` |
  | `ind.policy()` returning a `std::shared_ptr<GProblemPolicy>`; `b.setPolicy(a.policy())` to share the rules | a `std::shared_ptr<const GProblemPolicy>`, to look at: the rules are changed through an individual, `ind.settings()` and `ind.addConstraint()`, before a run; `b.sharePolicyOf(a)` |
- **First contact: a problem's name is written once** (source-breaking where a name below is gone):

  | Before | Now |
  |---|---|
  | `GIndividualFactoryT<MyProblem>("./config/MyProblem.json")` | `GIndividualFactoryT<MyProblem>()` reads `./config/<class_name>.json` (`Gem::Common::defaultConfigFile()`, as an algorithm's factory does); a path still names another file |
  | `individualManifest<Factory, "./config/MyProblem.json", "MyProblem">()` | `individualManifest<Factory>()`: file and module name from the `class_name`; both may still be given |
  | `GENEVA_DECLARE_INDIVIDUAL(... CONFIG ./config/<name>.json)` | `CONFIG` defaults to `./config/<name>.json` |
  | `runOptimization(argc, argv, GOptimizationProgram{.configFile, .userOptions, .prepare, .produce = [](GOptimizer &, const GOptimizationDescription &) {...}})` | `runOptimization(argc, argv, OptimizationSteps{.config_file, .user_options, .prepare, .optimize = [](GOptimizer &go) {...}})`; `optimize` may also take the description as its second parameter |
  | courtier: `GLauncherT<T>::Program{.userOptions, .prepare, .produce}` | `GLauncherT<T>::Steps{.user_options, .prepare, .produce}` |
  | `gpb.registerCLParameter(...)` for a program's own options | a settings struct with `keys()` and `Gem::Common::registerCLSettings(gpb, options)`; `registerCLParameter` is the parser's internal entry. `setting(...).implicitValue(v)` works for a `std::optional` member too. The examples' short options are gone: `GDirectEA` `-p`, `-s` (`--parallelization_mode`, `--server_mode`), `GDirectSwarm` `-c` (`--client`), `GConfigFileCreation` `-c`, `-o`, `-f` (`--creation_switcher`, `--use_operator`, `--file_name`) |
  | `libs/geneva/quickstart/` (the downstream template; two things were called "quickstart") | `libs/geneva/project-template/`; `01-getting-started/quickstart` stays the first example |
  | `examples/01-getting-started/direct-ea`, `direct-sa`, `direct-swarm` | `examples/07-without-goptimizer/` (an algorithm driven without GOptimizer; `direct-sa` is `direct-gsa`, classical simulated annealing as a GSA configuration) |
  | the template's `GStarterIndividual(prod_id, start, lower, upper)` and `addContent()` | gone: the individual is made by its factory (`buildGenome()`, `applyConfig()`) |
  | the marker `using genome_only = void;` | `static constexpr bool genome_only = true;` (the alias stays valid during the beta) |
  | `GGenomeT::archiveTag()` public | private (the registration's call; the tag is the `class_name`) |
  | CMake: `GENEVA_ADD_INDIVIDUAL_MODULE(<target> <sources>)`; `GENEVA_DECLARE_INDIVIDUAL(... MODULE <glue.cpp>)`; the variables `GENEVA_INDIVIDUAL_TARGET`, `GENEVA_INDIVIDUAL_ABI_OPTIONS` | `GENEVA_DECLARE_MODULE(<name> MODE load [SOURCES ...] GLUE <glue.cpp>)` only (`SOURCES` may be left out for `MODE load`); `_GENEVA_INDIVIDUAL_TARGET`, `_GENEVA_INDIVIDUAL_ABI_OPTIONS` are internal |
  | `GENEVA_DECLARE_INDIVIDUAL(...)` (it packages algorithms and GPU problems as well) | `GENEVA_DECLARE_MODULE(...)`, the same arguments; the old name is gone |
  | side-effect-free queries without `[[nodiscard]]` (`GGenomeBuilder::build()`, `GFactoryT::get()`, an algorithm's `halted()`, ...) | `[[nodiscard]]`: a dropped result is a compiler warning |
  | `GFUNCTIONINDIVIDUALCONFIGFILE`, `GNEURALNETWORKINDIVIDUALCONFIGFILE`, `GEXTERNALEVALUATORINDIVIDUALCONFIGFILE` | gone: the factory's default constructor reads the file they named |
  | `enum_names_v<E>` / `numeric_enum_values_v<E>` specialised in `Gem::Common` | `constexpr auto gem_enum_names(E)` in the enum's namespace, found by ADL; the values follow from it |

- **dietrich: `GDataLog` is the one way to a plot** (source-breaking). The plotter classes
  `GBasePlotter`, `GGraph2D`, `GGraph2ED`, `GGraph3D`, `GGraph4D`, `GHistogram1D`, `GHistogram1I`,
  `GHistogram2D`, `GFunctionPlotter1D/2D`, the collectors `GDataCollector*T`, the decorators
  (`GDecoratorT`, `GMarkerT`, their containers, `Dimensions`), `GPlotDesigner`, `makePlotter()`,
  `GDataLog::toDesigner()`, the emitter classes (`GPlotEmitterI`, `GRootEmitter`, ...,
  `makeEmitter()`, `DataFormat`) and the headers `dietrich/GPlotDesigner.hpp`,
  `GBasePlotter.hpp`, `GGraphPlots.hpp`, `GHistogramPlots.hpp`, `GDataCollectors.hpp`,
  `GDecorators.hpp` and `GPlotEmitter.hpp` were removed; plots are no longer serialized, cloned
  or compared. *Migration:* describe each plot as a `GPlotSpec` in a `GDataLog`
  (`dietrich/plotting/GDataLog.hpp`: `declareSeries()`, `overlaySeries()` for a series sharing a
  pad, `append()`) and write it with `writeToFile(path, backend)` or `plot(backend)`; the canvas
  settings are the log's (`setCanvasDimensions()`, `setAddPrintCommand()`,
  `setShowCanvasLabel()`). A setter of a plotter is a field of the spec:

  | was | now |
  |---|---|
  | `setPlotLabel()`, `setXAxisLabel()` (Y, Z), `setXAxisLogarithmic()` (Y) | `name`, `x_label` (`y_label`, `z_label`), `x_log` (`y_log`) |
  | `setPlotMode()`, `setLineWidth()`, `setLineStyle()`, `setDrawArrows()` | `plot_mode`, `line_width`, `line_style`, `arrows` |
  | `setDrawingArguments()`, `GHistogram2D::setDrawOption()` with `DrawOption2D` | `drawing_args`, ROOT's draw option as its string (`"SURF1"`, `"COLZ"`, ...); `DrawOption2D` was removed |
  | `setSurfaceProjection()`, `setDrawSurface()`, `setFloorShadow()`, `setSurfaceResolution()` | `projection`, `surface`, `floor_shadow`, `n_bins_x` / `n_bins_y` |
  | `setLegendPosition()`, `setLegendRoom()`, `setPadTitle()` | `legend`, `legend_room`, `pad_title` |
  | the histogram constructors' bins and range | `n_bins_x` / `n_bins_y`, `range_x` / `range_y` (default `DEFAULT_N_BINS`, 10 bins) |
  | `GFunctionPlotter1D/2D` (formula, range, `setNSamplesX()` / `Y`) | kind `FUNCTION_1D` / `FUNCTION_2D`, `function`, `range_x` / `range_y`, `n_bins_x` / `n_bins_y` |
  | `GGraph4D::setMinMarkerSize()` / `setMaxMarkerSize()`, `setSmallWLargeMarker()`, `setNBest()` | `marker_size`, `small_w_large_marker`, `n_best` |
  | `sortX()` | `GDataLog::setSortByFirstColumn(id, true)`; `false` switches it off again |
  | a projection of a 2-d histogram or a 3-d graph (`projectX()`, ...) | `GDataLog::declareProjection(source, column, n_bins)`: a 1-d histogram of one column, in its own pad |
  | a `GMarkerT` decorator | a `PlotMarker` in `GPlotSpec::markers` (with a height on a 3-d pad), drawn and labelled by every backend |

  What a spec cannot mean is refused when the log is written, naming the series: a setting its
  kind does not use (`range_x` on a 2-d graph, `arrows` on a 3-d graph, ...), 0 bins or samples,
  column names of a number its kind does not have, an integer histogram without a range, a
  function without its formula or range, marker sizes outside 0 <= minimum <= maximum, a marker
  without a height on a 3-d pad or with one on a 2-d pad. A 2-d histogram takes a fixed range
  along one axis alone, the other from the data, in every backend. Every backend draws a series as its draw style says
  (`drawStyleOf()`): a 2-d scatter plot as markers alone, an error-bar curve with its line, a 3-d
  curve as a line through markers. An integer histogram holds whole numbers (a fraction cut off)
  and refuses a value beyond 32 bits.
- **dietrich: one series without points no longer costs the figure** (behaviour change). A series with
  too few rows for its kind -- none, none above 0 on a logarithmic axis, or for a surface no three
  that form a triangle -- is left out with a warning, and a pad left without a series is an empty
  frame that says "no point to draw", in every backend. ROOT refused such a plot, and gnuplot,
  matplotlib and Octave could lose the pads beside it. `n_best` of a 4-d graph is followed by every
  backend, not by ROOT alone; a 4-d graph of one point is drawn. A range or size that is NaN or
  infinite, a range that runs backwards and a negative marker size are refused, naming the setting;
  a marker of size 0 is not drawn, only its label. A byte of a label that is no UTF-8 is shown as
  "?", with a warning. `GPlotSink` counts the bins of a histogram by the finite values.
- **dietrich: ROOT shows every series and marker of a pad** (behaviour change). The range of a pad --
  points, error bars, bins and their contents, the ranges of functions, markers, on a logarithmic axis
  only what lies above 0 -- is computed once, and the macro gives it to ROOT, which otherwise takes
  that of the first series: overlaid histograms, functions and 3-d points beside the first one were
  not drawn, and one value of 0 on a logarithmic axis hid most of the others. Overlaid histograms,
  functions and 3-d points have the colour of their place in the pad, 3-d points in matplotlib and
  Octave as well (all were red), 1-d histograms in Octave too. An overlay's own ROOT option no longer
  wipes the pad: "same" is added and the "A" of a 2-d graph dropped. Points or a map of one constant
  value are drawn. A value on the upper edge of a histogram's fixed range is counted in the last bin,
  as by the other backends; ROOT left it out. A semicolon in a title no longer becomes the title of the
  x axis, and the umlauts and accents of Latin-1 are written as ROOT reads them.
- **dietrich: a pad's legend can name a marker.** A `PlotMarker` with a `legend_label` is an entry of the
  legend, after the series, whose sample is the marker itself in its shape, size and colour, in every
  backend; a single series is still the pad's title and not listed. `GLegendEntry::marker` holds the
  place of the marker. ROOT sets the title of a logarithmic x axis clear of the exponents of its labels.
  The documentation program `effort_quality_front` (`libs/geneva/docprograms/`) uses it for the front
  between effort and quality of an evolutionary algorithm, found with `MC_MIN_SOLVER_BEST_FITNESS`.
- **dietrich: smaller repairs of the script backends and the export.** matplotlib draws histograms and
  4-d graphs of whole numbers beyond 64 bits; Octave draws the errors in x (without caps);
  `gem_plot_render.py` reads a CSV export whose column names are empty or hold a line break (it lost
  the first row of a column without a name), and an empty name is written as `""`.
- **dietrich: the data export is two backends, `PlotBackend::CSV` and `PlotBackend::NPZ`**, in
  place of `PlotBackend::DATA` with `setDataFormat()`. The CSV carries the manifest of the `.npz`
  as its first line (`# manifest.json: {...}`; the `# series` lines are gone) and quotes a column
  name as RFC 4180 has it (`Gem::Common::Record::csvField()`). `gem_plot_render.py INPUT` writes
  the matplotlib script the manifest carries beside the export, named after the whole input
  (`markers.csv.py`), and runs nothing; `--run-script` runs it and writes the figure. `fileExtension(PlotBackend)`
  (`dietrich/plotting/GPlotEnums.hpp`) gives a backend's extension.
- **geneva: the neural network's figures are data logs.** `GNetworkData::trainingDataPlot()` and
  `GNeuralNetworkIndividual::outputPlot()` return a `Gem::Dietrich::GDataLog`;
  `GNetworkData::toROOT()` and `GNeuralNetworkIndividual::writeVisualizationFile()` were removed
  (*migration:* `trainingDataPlot().writeToFile(path, backend)`). `createNetworkData()` takes the
  backend of the figure it writes (default ROOT). The header `writeTrainedNetwork()` writes holds
  the weights exactly (they had six digits), so it computes the outputs of the trained network.

## 8. Checkpointing

- **The checkpoint directory is created lazily**, at the first actual checkpoint write;
  merely configuring an algorithm (`settings().cp_directory`) no longer touches the
  filesystem.
- **A checkpoint names its algorithm inside the file**: the algorithm's mnemonic is its first
  field, and `loadCheckpoint()` and GOptimizer's check before it read it from there. The file name
  stays a convention, so a renamed checkpoint loads; `saveCheckpoint()` is public, and a
  checkpoint is no longer the plain `toFile()` archive of the algorithm.
- **A checkpoint names the Geneva that wrote it**: its version and commit follow the mnemonic.
  They are not compared -- a checkpoint of another commit loads when its format fits --, but a
  checkpoint that does not load is reported with both ("written by Geneva <version> (<commit>),
  this is <version> (<commit>)") before the underlying error. Checkpoints written before do not
  load.
- **A final checkpoint is written when a run halts** (file name tagged `final`) whenever
  checkpointing is enabled (`cp_interval != 0`); with checkpointing disabled a run
  performs no checkpoint I/O at all.
- **An algorithm used without `GOptimizer` goes on after the checkpoint's iteration** (behaviour change):
  `loadCheckpoint(path)` and `optimize()` counted from 0 again and made up to `max_iterations` further
  iterations. `max_iterations` now counts those before the checkpoint, as in a run resumed with
  `--checkpoint`. *Migration*: `optimize(iteration() + 1)` still works; to have more iterations, raise
  `max_iterations`.
- **`--checkpoint` refuses a checkpoint of another problem** (behaviour change): its individuals must be of the class
  and layout (parameters, groups, initialization ranges, bounds) of the program's seeds, or of those of its content
  creator, as for `--start_individual`. Such a run went on with the problem of the checkpoint, without a word
  that a changed configuration had no effect. The message names the difference, here and for
  `--start_individual`. A program without individuals of its own, and `loadCheckpoint()` of an algorithm used alone,
  compare nothing. *Migration*: resume with the configuration the checkpoint was written with, or start a new run
  with `--start_individual` from an individual of the changed problem.
- **SIGHUP and SIGUSR1 end a run cleanly** (Slurm: `--signal=USR1@<s>`): after the current
  iteration, with its final checkpoint; SIGTERM still ends it at once. The launcher installs the
  handlers in every process (`common/GStopRequest.hpp`); a program no longer registers one itself.
  The stop is one `std::stop_source` of the process: `requestStop()` and the signals request it,
  `stopRequested()` asks it, and `stopToken()` (new) lets a wait end at once, so that a consumer's
  wait for its batch, a client's halt and an external program's end no longer wait for their next
  look. A thread of its own takes the signals; a program that installs its own handler for SIGHUP
  or SIGUSR1 afterwards no longer gets the stop from that signal.
  A run that a stop request ends before anything was evaluated ends regularly without a result:
  GOptimizer copies no bests back and holds no individual (`empty()`), and says so once.
  An external evaluation program (the program backend, `GExternalEvaluatorIndividual`) is ended by
  a stop request by default (`end_on_stop_request`, a key of both): on a server a batch system's
  warning ends running local evaluations, which count as failed, so that the run stops and writes
  its checkpoint in time; on a client the end grace (`client_end_grace`) stops the program this way.
  With the key false a running program is waited for. Evaluations a stop request ended are no
  failures: an algorithm drops the iteration they belong to and ends with the state before it,
  which its final checkpoint holds (when it writes checkpoints), so that a resumed run goes on from
  there; a client that gets a stop request halts, sends no result for such an evaluation and ends,
  and the server hands the item to another client.
- **A meta-run is checkpointed and resumed like any run**: `GMetaEvolutionaryAlgorithm(const
  GEvolutionaryAlgorithm &)` takes over the settings of a configured EA, and example meta-optimizer
  builds its meta level from `config/GEvolutionaryAlgorithm.json` and the `--ea...` options. A
  meta-iteration that a stop request interrupts is dropped (the checkpoint holds the state before it;
  after an interrupted first one the meta-EA writes none): it uses up none of `max_iterations`, does not
  raise the stall counter, and the resumed run makes it again. A sub-run cut
  short is not scored. The in-process umbrella's sub-EA stops
  as its own configuration file says; the key `iteration_threshold` of
  `GMetaOptimizerIndividual.json` (and `setIterationThreshold()` / `getIterationThreshold()`) is
  removed: the length of a sub-run is the sub-EA's `max_iterations` alone. The solver calls of a sub-run
  are those it made (behaviour change): the number was computed with one iteration too many, which made
  configurations with many children look dearer than they are. The target `MIN_SOLVER_CALLS` is the number of
  solver calls per success (behaviour change): the calls of all sub-runs divided by the number of those that
  reached `fitness_target`, and the worst value if none did. It was the mean of the calls, which made a
  configuration that fails early the best. `MC_MIN_SOLVER_BEST_FITNESS` takes both means over the sub-runs
  that did not end early. The best fitness of a sub-individual that is maximized enters negated: the search
  went for the worst one.
- **The best settings of a meta-optimization are rated again after the search** (behaviour change): the
  best of many noisy ratings is too good, and the setting it belongs to is partly the luckiest one.
  `GMetaEvolutionaryAlgorithm` rates every setting in its archive of the bests with new sub-runs,
  `final_rating_factor` (default 3; 0: off) times `n_runs_per_candidate`, orders the archive by these ratings
  alone, and rates the best one once more; `bestGlobalFitness()` and the log give this last value, while the
  individual of `getBestGlobalIndividual()` keeps the rating it was chosen by. The ratings count as
  evaluations. They are left out, and the log says so, in a PARETO sorting mode, after a stop or an early end,
  and where `max_evaluations`, `max_duration` or a limit of the whole run leaves no room. The final checkpoint
  holds the ratings of the search. The key is in `GMetaOptimizerIndividual.json` and
  `GMetaOptimizerProgramIndividual.json`; a checkpoint of a meta-run written before does not load.
  *Migration*: an umbrella of one's own that implements `GMetaUmbrellaI` adds `finalRatingFactor()` (0: no
  such rating) and `finalRating()`.
- **The meta-optimizer's process mode**: `GMetaOptimizerProgramIndividual` (object library of the
  same name; example meta-optimizer with `--tune_program`) runs a finished program per
  sub-optimization with configuration files generated from a tuning description, and reads the
  best fitness its run records (`record_best_fitness`). Its keys in
  `GMetaOptimizerProgramIndividual.json`: `tuning_file` (the tuning description),
  `n_runs_per_candidate`, `max_concurrent_runs` (candidates at once,
  default 1), `sub_run_startup_allowance` and `sub_run_time_per_iteration` (a run may take the first
  plus the second times its budget, in seconds; 0 per iteration: no limit), `run_directory`
  (where the runs take place). A knob with `"scale": "log"` is searched as log10 of its value, each
  decade alike. The meta-EA evaluates at most `max_concurrent_runs` umbrellas at once
  (`GMetaUmbrellaI`), reports the candidates a stop request interrupted in one message, and with
  `max_duration` set it does not start a meta-iteration that would end beyond it.
- **The in-process meta-optimizer reads the tuning description of the process mode** (a breaking
  change for its configuration and code). `GMetaOptimizerIndividualT` tunes the knobs of the
  description its key `tuning_file` names (default `config/GMetaOptimizerInProcessTuning.json`,
  written when it is missing with the sub-EA's parents, cross-over likelihood and `learning_rate_c` and
  the start sigma of its adaption file; the part `knobs` only, parsed by the process mode's parser,
  `geneva/individuals/GMetaKnobs.hpp`). The size of the population is none of the default knobs: with
  sub-runs of equal length in iterations it stands for the number of evaluations, and the largest one
  wins. To search it, add `population/size` as a knob and limit the sub-runs by `max_evaluations`.
  A knob is a key of the sub-EA's configuration file, set with the new
  `Gem::Common::setSettingValue()` (read back with `settingValue()`), or of its adaption file
  (`sub_adaption_config`, default `config/GSubAdaption.json`, written with the library's start sigma
  when it is missing, and read through the new `GAdaptionRules(json, origin)`; empty: the
  configuration derived from the genome). The eleven fixed knobs
  and their keys (`init_n_children`, `sigma_range_lb`, ...), the derived ones (start percentages,
  ranges), `getNParents()` ... `getSigmaSigma()`, `addContent()`, `tunableSettings()`,
  `GMetaOptimizerIndividualFactoryT`, `registerIndividualFactory()`, the aliases `FACTORYTYPE`,
  `GEvolutionaryAlgorithm::tunableManifest()`, `TunableParam`, `EaTunable` and
  `GTunableManifest.hpp` are gone. Its factory is `Genome::GIndividualFactoryT`; the sub-individuals
  come from the factory of the tuned type, which reads `sub_individual_config`. A checkpoint of
  an in-process meta-run written before does not load. *Migration*: write the knobs as keys
  (`population/n_parents`, `population/size`, `defaults/double/sigma` ...); replace
  `GMetaOptimizerIndividualFactoryT<T>(file)` plus `registerIndividualFactory()` by
  `GIndividualFactoryT<GMetaOptimizerIndividualT<T>>(file)`.
- **`GMetaOptimizationMonitor` replaces `GOptOptMonitorT`** (stream "meta_optimization"): per
  iteration it records rank, fitness and every knob of the best candidates (`setNBest()`, default
  3) of either umbrella, and plots each over the iterations. `GOptOptMonitorT` with its eight fixed
  columns, whose first curve was titled "Number of solver calls", is removed. `howItEnded()` in
  `common/GCommonHelperFunctions.hpp` says how a program that `runExternalCommand()` ran ended.
- **A malformed JSON checkpoint or archive throws `Gem::Weft::GWeftException`** naming the path
  of the value in the document and the reason (text that is no JSON, a value of the wrong type, a
  missing key, an array of the wrong length, a number out of range, a malformed floating-point or
  hex string), as a malformed binary archive does; no exception of Boost.JSON leaves the codec.
  A JSON archive may nest up to 1024 levels; the parser's default of 32 refused the checkpoint of
  a swarm, which nests about 43.
- **weft writes no archive it cannot read back or that lost a value.** A second value written to a
  JSON archive outside any object throws `GWeftException` (it replaced the first), and so does a
  second read there; write several values as the members of a class. Both writers refuse what is
  nested deeper than the 1024 levels the readers follow. A binary archive holds at most 1048576
  elements of containers that take no bytes (an empty class, `std::monostate`): a forged count of
  them no longer fills the memory. An `enum` over `bool` and a `std::variant` that holds one type
  twice can be archived.
- **weft: a JSON archive holds texts of any bytes.** A text that is no UTF-8 (a file name in Latin-1, a
  text cut in the middle of a character) is stored as `{"not_utf8":"M\\xfcller.dat"}` in the place of
  its string and read back byte for byte; the archive was written before, but no longer readable. UTF-8
  texts are stored as before. An older version cannot read the new form. `weft/GUtf8.hpp` is public:
  `Gem::Weft::isUtf8()`, and `forEachUtf8()`, a walk over the characters and the bytes of none.
- **weft refuses to archive a smart pointer to a polymorphic, non-final type outside a registered
  hierarchy** at compile time; serialized inline, it lost the derived part of the object.
  `Individuals::TrainingSet` and `Genome::GIndividualFactoryT` are `final`; a courtier work item
  derived from `GProcessingContainerT` is declared `final`.
- **The personality-traits archive layout changed within the development series before the first beta**:
  the position-only traits of CGD / Nelder-Mead / parameter scan / GSA / ACO / PSO2011 and
  the parent-child traits now serialize their population position through the shared
  `GPositionPersonalityTraits` base (one added nesting level; the GSA/ACO
  `population_position_` and PSO `particle_` tags became `pop_pos_`). Checkpoints written
  by earlier development builds do not load; 1.11 checkpoints never loaded in 2.0
  anyway (see the top of this document).
- **A resumed run goes on with the run state of its algorithm**: Standard PSO 2011 (velocities,
  personal and global bests), the generalized simulated annealing (per-chain cooling clocks, best
  energies and stall counters), the ant colony optimization (its solution archive) and the EA's
  global step-size controllers ONE_FIFTH / CSA (global sigma, CSA evolution path) hold it in their
  member lists, so the checkpoint carries it, and only a new run builds it afresh; a state that
  does not fit the population (another swarm size, number of chains or archive size) is refused. Checkpoints of these algorithms written by earlier
  builds do not load. Nelder-Mead keeps the simplices of its checkpoint, the conjugate gradient
  descent its difference-quotient children and the parameter scan the count of its random scans.
  The first iteration of a resumed run is not the first of the run (`inFirstIteration()`,
  `afterFirstIteration()` answer for the run as a whole): the EA does not evaluate its parents
  again, the swarm moves on from its bests, and the gradient descent, Nelder-Mead and the
  generalized simulated annealing take the step that was due when the checkpoint was written.
  A resumed run asks its halt criteria before its first iteration: resumed from the final
  checkpoint under the limits it ended by, it does no iteration, so a chain that stopped after
  one algorithm's final checkpoint goes on with the next one. It keeps the best-individuals
  archive of its checkpoint as it is (the population is not offered to it again).
- **The run state of a new run is built in one hook, `initRunState_()`**, a protected virtual
  function of `GOptimizationAlgorithmBase` (empty by default). The setup calls it after
  `adjustPopulation_()` when a run starts fresh, never when it was resumed from a checkpoint;
  `init()` does what every start needs. No algorithm asks whether its run was resumed, so an
  algorithm a module adds keeps its state across a resume by the same rule: what carries a run
  is in the member list, what a new run starts with is built in the hook.
- **The result store of a work item exists once: courtier's `GTypedProcessableT`**
  (`courtier/GTypedProcessableT.hpp`). It derives `GProcessable` and holds what depends on the
  item's types: the stored results, the pre-/post-processors and their vetoes, with their
  accessors (`storedResult()`, `storedResults()`, `setNumberOfResults()`, ...).
  `GProcessingContainerT` and `GGenome` both derive it and keep only their own `process()`; a
  work item with a processing of its own derives it instead of `GProcessable`. These members
  are serialized one level deeper, inside a `GTypedProcessableT` object (their names stay), so
  checkpoints and archives of individuals and work items written before do not load.

## 9. Recording: monitors write streams

- **A recording framework in common** (`common/record/`, namespace `Gem::Common::Record`). The
  process-wide `recorder()` hands out streams -- named tables with fixed, typed columns
  (integers, floating point, bool, text, time stamps; optionally an automatic `time` column of
  the wall or the steady clock) -- to which any thread appends rows:
  `auto s = recorder().stream<std::uint64_t, double>("progress", {"iteration", "best_fitness"});
  s.append(i, f);`. Columns known only at run time are declared as a list of `GColumn`. The rows
  go to sinks: `GCsvSink` (the default) and `GJsonLinesSink` in common, `GPlotSink` in dietrich
  (the stream drawn as a `GDataLog` plot at its end, ROOT by default). `recorder().addSink(name,
  sink)` adds a sink to a stream before another part of the program -- or another library --
  declares it, e.g. a plot of courtier's end-of-run report.
- **One output rule for every file.** A stream writes `<directory>/<stream name>.<extension>`;
  the directory is `./records`, created when needed, set with `--record_dir` (courtier's launcher)
  or `recorder().setDirectory()`. Two open streams of one name are refused, naming both
  declarers -- two monitors of one class in one process need different stream names. An existing
  file is backed up at the first write; a run resumed from a checkpoint appends to the files of
  its monitors when their columns are the same, after cutting them back to the checkpoint: the
  rows the earlier run recorded after it -- after a crash, those since the last checkpoint, and a
  row cut in the middle -- are dropped (`GStreamOptions::resumeColumn`, `resumeAfter`; without a
  `resumeColumn` only a last row cut by a crash is dropped, and the drop is logged); the plot
  of a resumed stream reads the earlier rows from the stream's CSV file and draws the whole run.
  Each row is flushed to its file. Courtier's launcher closes all streams when `run()` ends -- also after
  an exception or a stop request; a program without the launcher calls `recorder().closeAll()`
  itself.
- **geneva: `GGenome::toCSV()` was removed.** It wrote an individual as a line of values joined
  by a comma and a tab, without quoting, with the words "dirty" and "has_errors" in place of a
  fitness -- a second way to what the recorder does. A program records an individual as a stream
  with one typed column per parameter (`recorder().stream<double, double>("best", {"var0",
  "var1"}).append(...)`, values from `parameterValues<T>()`), as `GAllSolutionsMonitor` does for
  every individual of a run; example parameter-usage shows it. `toJSON()` stays.
- **The shipped monitors record streams instead of writing files of their own.** Each declares
  its stream at the first INIT and appends at ITERATION; every row begins with
  `algorithm`, `iteration` (the algorithm's own) and `chain_iteration` (`GMonitorStream`). In a
  GOptimizer chain one stream (and one plot) holds every algorithm of the chain; the plots run over
  `chain_iteration`, which counts on through the chain, so they do not jump back when the next
  algorithm starts at 0. GOptimizer tells every algorithm how many iterations of the chain ran before
  it (`setChainOffset()`); a checkpoint carries that number, so a run resumed from a checkpoint
  of a later algorithm goes on counting where it stood. A copy of a monitor has no stream of its own. The default stream
  names: `GFitnessMonitor` "best_fitness" (it now writes its data), `GProgressPlotMonitor`
  "progress", `GAllSolutionsMonitor` "all_solutions", `GNAdaptionsMonitor` "n_adaptions",
  `GAdaptorPropertyMonitor` "adaptor_properties", `GProcessingTimesMonitor` "processing_times",
  `GMetaOptimizationMonitor` "meta_optimization"; `setStreamName()` changes it. `GStandardMonitor` writes
  its summary through the logger, as before, and is registered only when a program registers it.
- **The line of an iteration shows only values that can differ** (`GOptimizationAlgorithmBase::progressLine()`,
  written to the console and by `GStandardMonitor`). It was always `12: (0.0763, 0.0763) // best past: (0.0654,
  0.0654)`: the raw and the transformed fitness, of the iteration's best and of the best so far. Now each algorithm
  chooses one form at the start of its run:

  | Run | Line |
  |---|---|
  | the fitness is not transformed | `12: 0.0763 // best past: 0.0654` |
  | it can be transformed: the policy `SIGMOID`, a post-processor that runs, a start individual or a resumed best whose two values differ | `12: (3.2, 0.91) // best past: (2.8, 0.88)` |
  | no iteration is worse than the best so far: `ea` with `MU_PLUS_NU_SINGLE` or `MU_COMMA_NU_KEEP_BEST_SINGLE`, `errors` | `12: 0.0654`, or `12: (2.8, 0.88)` |

  An algorithm of your own states the last by overriding `iterationCanBeWorse_()`; a debug build checks the
  statement in every iteration. *Migration*: a script that reads the line must take a number as well as a pair, and
  a line without `// best past:`, whose value is the best so far. It must also look only between "Starting an
  optimization run" and "End of optimization reached": a program that lists its parameters as `0: 1.5` writes lines
  of the shortest form. This extracts the raw best so far from every form: `sed -nE '/^Starting an optimization
  run/,/^End of optimization reached/s/^[0-9]+: (.*best past: )?\(?([-+.0-9einf]+).*$/\2/p'`.
  `record_best_fitness` (below) writes the raw bests to a CSV file, whose columns do not depend on the algorithm.
- **A plot leaves out the points and markers that hold NaN or infinity**, with a warning: such a
  value made a ROOT macro or a Python script fail. The data exports (CSV, NPZ) keep every row.
- **`record_best_fitness` in `GOptimizer.json`** (default `false`) registers a `GFitnessMonitor`
  in every Geneva program, which then writes `records/run_best_fitness.csv` without code of its own. Up to
  2.0.0-beta1 the file was `records/best_fitness.csv`, the default of `GFitnessMonitor`, and a program that
  registered such a monitor itself ended with an error under the key, so that it could not be tuned in the
  meta-optimizer's process mode. *Migration*: read the new file; a program tuned in the process mode that is
  no Geneva program writes its result there.
- **`GFitnessMonitor` records the last iteration of an algorithm** whatever its `report_interval` (but 0): the
  process mode of the meta-optimizer took the fitness of the last reported iteration, which may be the
  first, for the result of a run. The other monitors record the reported iterations only.
- **A monitor does not end a run over what it does not need or cannot draw.** `GProgressPlotMonitor` without a
  profile watches a problem without `double` parameters; its landscape leaves out grid points whose
  evaluation fails, and is that of the function itself, without a post-processor of the individuals.
  `GAllSolutionsMonitor` with fitness thresholds leaves out an individual that was not evaluated, as those of
  the initial population. A profile of a parameter the individuals do not have, and for a
  landscape a range outside the parameter's bounds, is refused when the run starts, by name.
- **The monitors registered with an algorithm object stay registered** after a run of `GOptimizer`, which
  removes only its own, and see the end of a run that a halt broke off within an iteration.
- **`GIterationResultsFileLogger` is gone**; it recorded a part of what `GAllSolutionsMonitor`
  records. `GAllSolutionsMonitor::setFitnessOnly()` records what it did: the individual and its
  fitness values (raw or transformed, `setUseRawFitness()`), without parameters and validity.
- **What leaves the monitors.** The file names, their setters and the constructor arguments that
  took them (`setFileName()`, `GFitnessMonitor::setResultFileName()`, `setFileName_pth()`,
  `setFileName_pth2()`, `setFileName_txt()`);
  the canvas of `GFitnessMonitor`, which drew nothing (`setDims()`, `getDims()`, `getXDim()`,
  `getYDim()`); the text layout of `GAllSolutionsMonitor` (`setPrintWithNameAndType()`,
  `setPrintWithCommas()`, `setShowIterationBoundaries()` -- a CSV file has a header line and
  commas); `GProcessingTimesMonitor`'s two canvases (one plot now:
  `setCanvasDimensions()`). Constructors: `GAllSolutionsMonitor(fitness_thresholds)`,
  `GAdaptorPropertyMonitor(channel)`, `GProcessingTimesMonitor(n_bins_x, n_bins_y)`. The constants `DEFAULTROOTRESULTFILEOM`, `DEFAULTXDIMOM` and
  `DEFAULTYDIMOM` are gone. 2.0 keeps no archive compatibility: a checkpoint written before
  this change that holds such a monitor is not meant to load.
- **Corrected on the way.** The progress plotter of a GOptimizer chain kept only the last algorithm's
  data; `GNAdaptionsMonitor` and `GAdaptorPropertyMonitor` shared the default file `NAdaptions.C`.
  `GAdaptorPropertyMonitor` with `setMonitorBestOnly()` records the sigma the best individual
  carries (from its archive entry), no longer the configured start sigma.
  A CSV row whose text holds a line break spans several lines of the file; it is now read as one
  row, so it survives the cut-back of a resumed file and reaches `GCsvSink::readRows()` and the
  plot of a resumed stream. A stream one of whose sinks fails to open takes no further row
  (before, the next rows went to sinks that were never opened), and the end of a handle and
  `closeAll()` report a failure of a sink of any type through the log.
- **The monitors share what they had each.** `GRecordingMonitor` holds the stream and its name
  (`setStreamName()`, `streamName()`) of every recording monitor, `GPlottingMonitor` the canvas
  (`setCanvasDimensions()`, `canvasDimensions()`) and the print command (`setAddPrintCommand()`,
  `addPrintCommand()`) of those that draw; `GProcessingTimesMonitor` gains the print command.
  `GProgressPlotMonitorT<fp_type>` is `GProgressPlotMonitor`, for double variables (the only type
  registered for a checkpoint); a profiled variable without a name is "var<index>" on its axis as in
  its column, and `getLabel()` is gone. `GAdaptorPropertyMonitorT<num_type>`, whose parameter was not
  used, is `GAdaptorPropertyMonitor`: it records the sigmas of one value channel
  (`setChannel(Genome::ChannelTag)`, double by default; the bool channel is refused), in place of an
  adaptor name and a property name of which only "GDoubleGaussAdaptor", "GFloatGaussAdaptor",
  "GInt32GaussAdaptor" and "sigma" recorded anything -- every other value recorded nothing, without a
  word. `readAdaptionSigmas()` takes the channel in place of the adaptor name.
- **The log file is a stream.** `GRecordLogTarget` (columns time, severity, source, text; plain
  text with `GTextSink`) replaces `GFileLogger`; a target may override `log(message, LogType)`.
- **courtier's end-of-run report.** When the launcher releases a consumer that counts something,
  the consumer appends one row of its counters to the stream `courtier`
  (`GBaseConsumerT::recordEndOfRun()`, `endOfRunFigures()`): a networked consumer its connected
  clients, if it can tell, and its requeued items, dropped, foreign and dropped late returns and
  empty checkouts. A local consumer counts nothing and writes no report.
- **A recorded CSV file reads back as values.** `GCsvSink::readValues(file, columns)` returns the
  rows of a file the sink wrote as `GRow`s of the values that were written (the inverse of the
  writer, so the words of a bool and the format of a time stamp are stated once); a row with a
  field that is no value of its column's type is left out. `asNumber(GValue)` gives a value as a
  number: a bool as 1 or 0, a text as 0, a time stamp as the seconds since the epoch. The plot
  sink reads the earlier rows of a resumed stream through both. `readRows()` stays.
  `readCsvRow(std::istream &)` reads a CSV text row by row, by the same rules: a row ends with a line
  feed or with CR LF, and a last row without its line break is taken as cut and not returned.
- **A sink that fails to write takes the rows from no other sink**; `append()` still throws its failure.
  A resumed stream says in the log how many rows it drops, those written after the checkpoint and those
  it cannot read. `GJsonLinesSink` takes a text that is not UTF-8 (a program's output in Latin-1) as
  Latin-1, so that its row stays valid JSON; a resumed stream dropped such a row.
- **Numbers and random numbers at their limits.** `evenlySpaced()` and `evenlySpacedAt()` give both ends
  of an interval of 64-bit integers exactly. `stringToDoubleVec("+1,2")` takes a leading plus, as a
  single number does. A draw after one that failed, because no producer of random numbers was left,
  throws again; it crashed.
- **A draw that waits for random numbers says so.** A `QUEUE` proxy that waits longer than 10 s for a
  package logs a warning, and again every 60 s, as the call that starts the producer threads does; the
  process gives one warning per interval, however many threads wait. The wait itself has no limit, as
  before.
- **Ended producers of random numbers are replaced on request.** `GRandomFactory::nRandomNumberThreads()`
  counts, once the producers run, those that live, and `setNRandomNumberThreads()` compares its request
  with them: asking for the same number again starts new ones for those that ended with an error, for
  example for want of memory. It started nothing before.
- **A forked process that draws gets an error.** If the producers ran before a `fork()`, a request for
  random numbers in the child throws and says what to do (draw before the fork, or `exec()`); the child
  repeated the numbers of its parent and then waited for ever. A package that a proxy held at the fork
  can still be used up in the child, with the same numbers as in the parent. `getSeed()`, and with it a
  new `LOCAL` proxy, gives the child seeds of its own.
- **The meta-optimizer's process mode reads the recorded best fitness as the recorder wrote it**, through
  `readCsvRow()`: also with a decimal comma in the program's locale, for a value close to 0 such as
  1e-310 (its evaluation failed) and with a comma in a quoted text. A last row cut before its line
  break no longer counts, and a field that is no number is refused with the file's name.
- **A refused setting names its key, its value and its rule.** The `check()` of every algorithm's
  settings and of the genome's settings says `<key> is <value>; it must be <rule>` (`n_ants is 0;
  it must be at least 1`, `neighborhoods.count is 0; ...`); the messages that named an internal word
  (`Got invalid number of ants`, `UP must be positive`) are gone. A checkpoint given with `-f` that does
  not exist is named as the checkpoint, one of another algorithm than the first of `-a` is refused in
  one line that names that algorithm, and a malformed adaption file is reported as "The adaption
  file ... is not valid JSON". `GOptimizationDescription::nProducerThreads()` is
  `nRandomNumberThreads()`.

---

*For the day-to-day authoring model with worked examples, see
`docs/writing-optimization-problems.md`, `libs/geneva/quickstart/` (minimal) and
`libs/geneva/examples/01-getting-started/parameter-usage/`.*
