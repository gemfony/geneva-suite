# Writing an optimization problem in Geneva (flat genome + OA-owned adaption config)

Geneva separates **what** is optimized (the problem's genome — a flat list of parameters with a
fixed structure) from **how** it is mutated (the adaptors — owned by the optimization algorithm, not
the genome). This guide covers the current API after the "config-strip": the genome builder is
**structure-only**, and adaptors live on an **OA-owned `GAdaptionConfig`**.

Canonical examples: `quickstart/` (minimal), `examples/03_GParameterObjectUsagePatterns`
(parameter patterns), `examples/09_GNeuralNetwork` (an architecture-decoded flat genome).

## 1. Subclass `GGenomeT` and override `evaluate()`

```cpp
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"

namespace Genome = Gem::Geneva::Genome;

class MyProblem : public Genome::GGenomeT<MyProblem> {    // CRTP: pass yourself
public:
    using genome_only = void;                                      // no data members beyond the genome
    static constexpr std::string_view class_name = "MyProblem";   // its name, also its archive tag
    MyProblem() { buildGenome(); }                                 // build the STRUCTURE in the ctor
    MyProblem(const MyProblem &) = default;

protected:
    std::vector<double> evaluate() override {
        auto const x = this->parameterValues<double>();            // read the (range-folded) values
        double sum = 0.;
        for(double v : x) { sum += v * v; }
        return {sum};                                              // one entry per criterion; minimized by default
    }

private:
    void buildGenome() {
        Genome::GGenomeBuilder b;
        b.addDoubleGroup(5, -10., 10.).init(1.0);                  // STRUCTURE only -- no adaptor here
        this->setGenome(b.build());
    }
};
```

`GGenomeT<derived_type>` supplies the clone/load/compare/serialize machinery and registers the class for
checkpoints and the network under its `class_name`: no registration line is written. The `class_name` is
required and unique among the problem classes of a program (a class template builds one per instantiation
with `Gem::Common::templateClassName<"MyProblem", N>()`). Your genome is a
flat set of value channels (double / float / int32 / bool); read it with `parameters<T, N>()` (a
fixed number of values), `parameterValues<T>()`, `fpParameterValues()`, or — for a structured genome — a `GGenomeArchitecture` decoder (see ex09).

## 2. Build the genome STRUCTURE with `GGenomeBuilder`

The builder defines parameters and their **structure only** (count, init value, bounds/range,
optional label). It does **not** attach adaptors.

```cpp
Genome::GGenomeBuilder b;
b.addDouble(0., -1., 1.);              // one constrained double in [-1, 1)
b.addDoubleGroup(4, -2., 2.);          // ONE group of 4 constrained doubles (shared adaptor later)
b.addDoubleArray(3, -3., 3.);          // 3 independent groups of 1
b.addDoublePlainGroup(8, -1., 1.);     // UNBOUNDED doubles; the range is just the init perimeter
b.addInt32Group(3, 0, 9);              // constrained int32s
b.addBoolArray(2);                     // booleans
b.addDoubleGroup(2, -1., 1.).label("position"); // a label groups params for config-by-label
this->setGenome(b.build());
```

`ParamHandle` modifiers (chainable): `.init(v)`, `.perimeter(lo, hi)`, `.label(name)`,
`.adaptionMode(mode)`. A handle from an `add*Array`/`add*Group` call applies to **every** group it
created.

### Bounded vs unbounded, and the normalized coordinate model

Geneva stores a floating-point parameter in a **normalized internal coordinate** (confined to the
centered unit interval `[-0.5, 0.5)` for a bounded parameter) and presents the user-visible **external**
value — the one your `evaluate()` sees via `parameterValues<T>()` — as its affine image. You never
deal with the internal coordinate directly; the model only changes how you think about two things:

- **Bounded vs unbounded is a single choice at build time.** A bounded parameter (`addDouble(init, lo,
  hi)`, `addDoubleGroup`, …) has a hard `[lo, hi)` wall: a mutation that overshoots is folded back into
  range, and assigning an out-of-range external value (including exactly `upper`) **throws**. An
  unbounded parameter (`addDoublePlainGroup`, `addDouble(init)`, …) has no wall — it may roam ℝ; its
  `[min, max]` is only the init perimeter / mutation scale (e.g. a neural-net weight seeded in `[-10,10]`
  may reach 200). `.perimeter(lo, hi)` narrows the random-init region (it may be tighter than a bounded
  parameter's wall).
- **Mutation magnitudes are fractions of the parameter's range.** The Gauss σ (and σ-bounds), the
  GD/CGD finite step and the PSO velocity fraction are dimensionless fractions of the range: `σ = 0.1`
  means "10% of this parameter's range" for *every* parameter and *every* problem, so re-ranging a
  parameter never requires re-tuning its σ. Rates and probabilities (`sigma_sigma`, `ad_prob`, ACO `xi`)
  are dimensionless and unaffected.

## 3. Author adaptors on the OA-owned `GAdaptionConfig`

Adaptors are configured **per optimization algorithm**, on a `GAdaptionConfig` built from the
genome's structure. Use the fluent API to attach a kernel to a group (by index or label):

```cpp
namespace OA = Gem::Geneva::OptimizationAlgorithms;

MyProblem proto;                                                   // a prototype to read the structure
auto cfg = OA::makeAdaptionConfig<OA::GEAAdaptionConfig>(proto);   // or GAdaptionConfigBase
cfg->groupDouble(0).gauss(0.5, 0.8, 1e-3, 2., 1.);                 // sigma, sigma_sigma, min, max, ad_prob
cfg->groupInt32(0).intGauss(0.5, 0.8, 1e-3, 2., 1.);              // integer Gaussian
cfg->groupBool(0).flip(1.);                                        // bit-flip
cfg->forLabel("position").gauss(0.3, 0.8, 1e-3, 1., 1.);          // configure by structural label
```

`makeAdaptionConfig<config_type>(genome)` returns a `shared_ptr<config_type>` sized to the genome's groups.
The config is validated against the genome (`checkConsistency`) when it is adopted, and it must give
every active group an adaptor: a group left without one is refused at the start, naming the group and
both ways out -- an adaptor, or `.adaptionMode(adaptionMode::NEVER)` for a group meant to stay fixed.

## 4. Distribute the config to the optimization algorithm

None is needed: an adapting algorithm that is given none derives the default (section 5). To give
one, the most specific way wins:

- **To the algorithm itself** — `go.addAlgorithm("ea", cfg);`, `go.addAlgorithm("ea", "my-ea.json", cfg);`
  (with the algorithm's settings from that file: written with the defaults if absent, read if present),
  or `oa_ptr->setAdaptionConfig(cfg);` on an algorithm object configured in code (`go.addAlgorithm(oa_ptr)`).
- **Through GOptimizer, for one mnemonic** — `go.registerAdaptionConfig("ea", cfg);`: every EA of the
  chain without a configuration of its own adopts it, also one chosen at start-up with `-a`.
- **Through GOptimizer, for every adapting algorithm** — `go.registerAdaptionConfig(cfg);`.
- **The problem's own** — a content creator whose individual provides the `buildAdaptionConfig` hook
  (section 6; `GGenomeFactory::getAdaptionConfig()`): GOptimizer hands it to an adapting algorithm that
  has none of the above, so a loaded problem brings its configuration without a line in `main()`.
- **Self-driven adaption (no OA)** — to adapt a genome outside an algorithm:
  ```cpp
  OA::StandaloneAdapter adapter(genome, cfg);
  adapter.adapt(genome);                              // mutates in place
  ```

The program's `main()` hands Geneva to courtier's launcher, which owns the command line, the
consumer and the role of the process; the optimization runs on the submitter only, in a function
the program gives it:
```cpp
int main(int argc, char **argv) {
    return Gem::Geneva::runOptimization(argc, argv, {.produce = [](GOptimizer &go, const auto &) {
        go.registerContentCreator(factory);
        auto best = go.optimize().getBestGlobalIndividual<MyProblem>();
        return 0;
    }});
}
```
A program that sets something on the launcher first (a consumer chosen in code, a module path, the
item processor of a client) builds Geneva's description and the launcher itself, the long form of
`libs/geneva/examples/02_GParaboloid2D`.

An error the program does not handle -- a configuration file that cannot be applied, say -- ends
the program with its message and the exit code 1, also under MPI, where `mpirun` then ends the
whole job: Geneva's description (`GOptimizationDescription`, built by `runOptimization()`) installs
`Gem::Common::installFatalReport()` (`common/GFatalReport.hpp`) as the terminate handler. A
program without it calls it in the first line of `main()`.

## 5. Adapting without a config: the default is derived, and said so

An adapting algorithm (EA, SA, or a loaded one deriving from `GParChild`) that has **no** adaption
config from any of the ways above derives one from the genome, `OA::defaultAdaptionConfig(genome)`: a
Gauss adaptor on every floating-point group, an integer Gauss adaptor on every int32 group and a flip
adaptor on every bool group, with the library defaults (`DEFAULTSIGMA` = 0.025 of the range and its
neighbours in `GOptimizationEnums.hpp`, `DEFAULTFLIPADPROB` = 0.05); a group marked `NEVER` stays fixed.
It logs at the start of its run that it does so. The same function with numbers of one's own
(`OA::AdaptionDefaults`) is a quick way to a configuration to register:

```cpp
go.registerAdaptionConfig(OA::defaultAdaptionConfig(proto, {.sigma = 0.1}));
```

## Why this split?

The genome is pure data (structure + values + fitness); the same problem can be optimized by EA, SA,
swarm, gradient descent or a parameter scan without changing the individual, because the mutation
strategy is the algorithm's concern, authored on its own config. This is what makes a Geneva
individual transport-cheap (a flat genome with a shared, immutable layout) and lets one problem
definition run serially, multi-threaded, over MPI or via websockets unchanged.

## 6. Packaging a problem: compiled in, or loaded at runtime

A problem can reach an optimizer two ways, and one individual can be packaged **both** ways at once
from a single source:

- **Compiled in** — your program `#include`s the individual and constructs it (`new MyProblem(...)` /
  `GOptimizer::registerContentCreator`). This is the classic path and always available.
- **Loaded at runtime** — the individual is a shared object (`libMyProblem.so`) that the generic
  optimizer `dlopen`s on request (`--individual path/to/libMyProblem.so`), reads its config, and runs.
  This is the model Geneva ships and defaults to; the shipped library itself contains **no** concrete
  problem individuals.

### What a loadable individual needs

To be built by the generic factory (and thus loadable), the individual is a **Tier-2, config-driven**
flat individual — it supplies the static hooks `GIndividualFactory<derived_type>` calls (see section 3
of `GIndividualFactory.hpp` and the `GFunctionIndividual` / `GLineFitIndividual` examples):

- a public default constructor,
- a nested `struct Config` holding the configurable values,
- `static void describeConfig(GParserBuilder&, Config&)` — registers the config-file options,
- `static GenomeData buildGenome(const Config&)` — builds the structure-only genome,
- optionally `static void applyConfig(derived_type&, const Config&)` and
  `static std::shared_ptr<...GAdaptionConfigBase> buildAdaptionConfig(const GGenome&, const Config&)`.

**External data is no obstacle.** A loaded `.so` runs in the host process with full, unsandboxed
runtime access: name the resource (data file, URL, database, helper program) in `Config`, and open it
in `buildGenome`/`applyConfig`. Data need not be resident — a large-data individual keeps a file
handle or memory-map as a member and streams in `evaluate()`; `GLineFitIndividual` reads its
`(x,y)` points from a config-named file, `GExternalEvaluatorIndividual` launches an external evaluator.

### The module "glue" translation unit

The individual registers itself for checkpoints and the network, as a compiled-in one does: `GGenomeT`
registers it under its `class_name` when the module is loaded. A module's glue may also carry the line
`GEM_REGISTER_ARCHIVABLE(MyProblem)` (`weft/GArchivePolymorphic.hpp`); for a class derived from
`GGenomeT` it registers the same tag and changes nothing. That line is meant for modules only; a class of
a program does not write it.

The module adds one small **glue** TU carrying the fixed entry point the loader resolves via `dlsym`:

```cpp
#include <boost/config.hpp>                     // BOOST_SYMBOL_EXPORT
#include "common/GModuleManifest.hpp"           // GemModuleManifest
#include "geneva/genome/GIndividualFactory.hpp"
#include "geneva/genome/GIndividualPlugin.hpp"  // Gem::Geneva::individualManifest<>
#include "MyProblem.hpp"

extern "C" BOOST_SYMBOL_EXPORT const GemModuleManifest *gem_module_manifest();
extern "C" BOOST_SYMBOL_EXPORT const GemModuleManifest *gem_module_manifest() {
    return Gem::Geneva::individualManifest<
        Gem::Geneva::Genome::GIndividualFactory<MyProblem>,
        "./config/MyProblem.json", "MyProblem">();
}
```

The `extern "C"` wrapper is the only irreducible boilerplate — its symbol name is fixed for the loader,
so no template can synthesize it. Everything else is the typed `individualManifest<>` helper, which
stamps the module's toolchain-compatibility fingerprint and its module-ABI version (both validated before
any C++ contribution runs) and one INDIVIDUAL contribution. The config path is auto-created with the
individual's defaults if absent.

### Declaring the package in CMake

`GENEVA_DECLARE_INDIVIDUAL` packages the individual — it compiles the sources you list into the right
target types and **never modifies or generates any C++**:

```cmake
GENEVA_DECLARE_INDIVIDUAL(MyProblem
    MODE    both                       # load | compile | both
    SOURCES MyProblem.cpp              # the individual (class + its archive tag); into both targets
    PLUGIN  MyProblemPlugin.cpp        # the glue TU above; into the module .so ONLY
    CONFIG  ./config/MyProblem.json)   # recorded for config materialization
```

- `MODE compile` / `both` builds an **object library** `MyProblem-obj` that a compile-in consumer
  links (so the individual's registration for checkpoints and the network is never stripped).
- `MODE load` / `both` builds the module `libMyProblem.so` (object files + the `PLUGIN` glue), linking
  **no** Geneva libraries — their symbols resolve from the host at load time.
- `PLUGIN` goes into the module only: the manifest symbol name is fixed, so a compile-in binary that
  links two individuals must not contain two copies of it.

**The one hard rule:** a single *process* must never both compile-in and load the same individual — Geneva
allows exactly one optimization problem per process and refuses the second claim, naming both sources. (The
same `.cpp` compiled into several *separate* binaries is fine; each is its own process.)

See `examples/18_GLoadableIndividual/` for the end-to-end reference: a loadable problem `.so`, run by
the installed generic optimizer `geneva-optimize --individual ./libMyProblem.so`, and the CTest that
doubles as the single-process-singleton proof. To ship
an *optimization algorithm* rather than a problem, `examples/20_GLoadableOA/README.md` is the same story one
layer up.

### Stamping a program with its build

A server of the networked consumers greets each client with the commit of Geneva and the identity
of the user's program; a client whose program has another identity ends instead of computing with
other code. A program gets its identity from one line of CMake per executable:

```cmake
GEM_STAMP_PROGRAM(MyOptimizer)                        # the commit of this project's sources
GEM_STAMP_PROGRAM(MyOptimizer IDENTITY "release-7")   # or a text of one's own
```

Without `IDENTITY` the identity is the commit of the project's sources, taken from git at every build
when the project is inside a git work tree, at its top or in a subdirectory (the id of that
repository's HEAD, `-dirty` appended when one of its tracked files has changed); without git the program is not stamped, CMake says so, and a client logs once that its
program is not checked. A program may also call `Gem::Common::setProgramIdentity()` itself, before it
makes its consumer. Only executables are stamped; a loadable module is checked by the module loader.
The quick start's template stamps its two programs.

The commit does not see the options a program is built with. Where an option changes what the
program sends over the network -- float or double parameters, say -- two builds of one commit greet
each other as equal and then cannot read each other's items. Such a program puts the option into
its identity, with a text of its own (`IDENTITY` replaces the commit, so the text names everything
that is to be checked):

```cmake
GEM_STAMP_PROGRAM(MyOptimizer IDENTITY "release-7-float")
```

Example 14 (`GCUDAWorker`) stamps its float or double build in this way.
