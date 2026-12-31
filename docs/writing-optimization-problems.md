# Writing an optimization problem in Geneva (flat genome + the algorithm's adaption configuration)

Geneva separates **what** is optimized (the problem's genome — a flat list of parameters with a
fixed structure) from **how** it is mutated (the adaptors — owned by the optimization algorithm, not
the genome). This guide covers the current API after the "config-strip": the genome builder is
**structure-only**, and adaptors live on an **OA-owned `GAdaptionConfig`**.

The words, as Geneva uses them: a **problem** is the user's class (derived from `GGenomeT`), an
**individual** is one candidate solution of it (an object of that class), and the **genome** is its
parameters. A **module** is a shared library (`.so`) loaded at run time that contributes a problem,
algorithms or evaluation marshallers.

Canonical examples: `libs/geneva/project-template/` (a project of its own), `examples/01-getting-started/parameter-usage`
(parameter patterns), `examples/02-problems/neural-network` (an architecture-decoded flat genome).

## 1. Subclass `GGenomeT` and override `evaluate()`

<!-- compiled: libs/geneva/docprograms/guide/guide_sections.cpp [guide-problem] -->
```cpp
#include "geneva/genome/GGenomeT.hpp"
#include "geneva/genome/GGenomeBuilder.hpp"

using namespace Gem::Geneva; // Genome:: for the genome, OA:: for the algorithms

class GMyProblem : public Genome::GGenomeT<GMyProblem> {    // CRTP: pass yourself
public:
    static constexpr bool genome_only = true;                    // no data beyond the genome
    static constexpr std::string_view class_name = "MyProblem"; // its name, also its archive tag
    GMyProblem() { buildGenome(); }                              // build the STRUCTURE in the ctor

protected:
    [[nodiscard]] std::vector<double> evaluate() const override {
        auto const x = this->parameterValues<double>();            // read the (range-folded) values
        double sum = 0.;
        for(double const v : x) { sum += v * v; }
        return {sum};                                              // one entry per criterion
    }

private:
    void buildGenome() {
        Genome::GGenomeBuilder b;
        b.add<double>(5, Genome::Bounds{-10., 10.}).init(1.0);     // STRUCTURE only, no adaptor
        this->setGenome(b.build());
    }
};
```

`GGenomeT<derived_type>` supplies the clone/load/compare/serialize machinery and registers the class for
checkpoints and the network under its `class_name`: no registration line is written. The `class_name` is
required and unique among the problem classes of a program (a class template builds one per instantiation
with `Gem::Common::templateClassName<"MyProblem", N>()`). Your genome is a
flat set of value channels (double / float / int32 / bool); read it with `parameterValues<T, N>()` (a
fixed number of values), `parameterValues<T>()`, `parameterValues<T>("label")` (the parameters of a
label, section 2), `fpParameterValues()`, or — for a structured genome —
`parameterValues<T>(Genome::ContainerPath{"hidden"})` (the parameters of a container, section 2; the
example neural-network reads each layer of its network so). The writers carry the same names with `set` in front
(`setParameterValues<T>()`), and `bounds<T>()` returns the bounds of each parameter, an empty
`std::optional` for one without bounds.

`evaluate()` reads the sizes of the genome from the genome -- the number of values a reader returns,
`countParameters<T>()`, the values of a container -- and assumes no constant of its own: the structure
belongs to the genome, not to the code that evaluates it. `parameterValues<T, N>()` checks its N on
every call and throws a `GException` that names N and the number of values the genome has.

Where the objective has no value -- the root of a negative number, a division by zero, a simulation that
did not converge -- `evaluate()` returns the worst case, `return {this->worstCase()};`, which the search
simply avoids (with several criteria once for each). An infinity on the worst side, `+infinity` when
minimizing, does the same. Two kinds of results count as a failed evaluation, as an exception does: NaN,
which is no value to compare, and the best value possible, when minimizing `-infinity` and the lowest
double, when maximizing `+infinity` and the largest double. No other candidate could ever replace such a
result, and it is mostly a mistake: the logarithm of 0, or an error code with the wrong sign. After a
failed evaluation the algorithm goes on without the candidate where it can and ends early where it cannot.

`evaluate()` is `const`: it reads the individual and cannot change its parameters, so a result is
always stored with the parameters that produced it. Changing an individual during its processing is
the job of the pre- and post-processor. Conjugate gradient descent, Nelder-Mead, the error estimation
and the parameter scan take each value for that of the point they submitted, so under them a
processor that tries to change the individual gets an exception and the evaluation fails; it may
change a `clone()`. The genome's own writing functions see to that. An individual with data members of
its own that a processor may change calls `beforeContentChange_("what changes")` before it changes
them; a change through a `const_cast`, or through a span or reference fetched before the processing and
kept, is not seen. A member that `evaluate()` must write although it is no part
of the individual -- a cache, a counter, an open file handle -- is declared `mutable`.

An individual that holds something by `std::shared_ptr` -- training data, a table, a file handle --
shares it with its clones, and the clones are evaluated at the same time in other threads. Such an object
is only read in `evaluate()`, or it guards itself. An evaluation that runs an algorithm of its own (a
meta-optimization) creates that algorithm in `evaluate()`, in each call: as a member it would run in
several threads at once. For the same reason `settings()` and `addConstraint()` of an individual are
called before a run only: the rules they change are shared with the clones as well.

## 2. Build the genome STRUCTURE with `GGenomeBuilder`

The builder defines parameters and their **structure only** (count, init value, bounds/range,
optional label). It does **not** attach adaptors.

<!-- compiled: libs/geneva/docprograms/guide/guide_sections.cpp [guide-builder] -->
```cpp
Genome::GGenomeBuilder b;
b.add<double>(Genome::Bounds{-1., 1.}).init(0.);              // double in [-1, 1), start 0
b.add<double>(4, Genome::Bounds{-2., 2.});                    // ONE group of 4 doubles
b.add<double>(3, Genome::Bounds{-3., 3.}).separateGroups();   // 3 independent groups of 1
b.add<double>(8, Genome::Unbounded{.init_range = {-1., 1.}}); // no bounds
b.add<std::int32_t>(3, Genome::Bounds{0, 9});                 // int32s in [0, 9]
b.add<bool>(2).separateGroups();                              // booleans
b.add<double>(2, Genome::Bounds{-1., 1.}).label("position");  // a label for the config
this->setGenome(b.build());
```

One template adds every type: `add<T>(n, spec)` adds n parameters of type T (`double`, `float` or
`std::int32_t`) that share one adaption group, `add<T>(spec)` adds one, and `add<bool>(n)` and `add<bool>()`
add bools, which have no range. The range is
`Genome::Bounds{lower, upper}` or `Genome::Unbounded{.init_range = {lo, hi}}`, and its numbers have
the type of the parameter (`-5.f` for a float, `0` for an int32). A call that could be misread does
not compile: a floating-point number as the count, numbers without the name that says what they are,
a range for a bool. A count of 0 and a range with `lower > upper` are refused when the call runs.

`GParameterHandleT` modifiers (chainable, in any order):

- `.init(v)` or `.init(std::vector)` — start values, one for all or one per parameter. Without a
  start value a parameter starts in the middle of its init range (a bool as `false`); `randomInit()`
  draws it inside the init range, as the algorithms do for every individual they add to their
  population.
- `.separateGroups()` — one adaption group per parameter. It is called before further parameters of
  the same type are added.
- `.initRange(lo, hi)` — bounded parameters only, see below.
- `.fixed()` — the parameters keep their start value: no algorithm adapts them, and `randomInit()`
  leaves them alone. The reading and writing calls select them with `ActivityMode::FIXED`, the
  others with `ActivityMode::ADAPTED`; their default is `ActivityMode::ALL`.
- `.label(name)` — a name for the parameters, by which the adaption configuration addresses them
  (section 3) and `parameterValues<T>("name")` reads their values, in genome order.

### When the problem has structure: containers

A flat genome needs nothing more: every parameter above lies in the root of the genome. A problem with
structure -- the layers of a neural network, say -- may put its parameters into named containers,
which may hold containers in turn:

<!-- compiled: libs/geneva/docprograms/guide/guide_sections.cpp [guide-containers] -->
```cpp
Genome::GGenomeBuilder b;
auto hidden = b.addContainer("hidden");                       // a container in the root
hidden.add<double>(8, Genome::Bounds{-2., 2.}).label("weights");
hidden.add<double>(4, Genome::Bounds{-2., 2.}).label("biases");
auto output = b.addContainer("output");
output.add<double>(4, Genome::Bounds{-2., 2.}).label("weights");
output.addContainer("bias").add<double>(Genome::Bounds{-2., 2.}); // path "output/bias"
this->setGenome(b.build());
```

`evaluate()` reads a container by its path:
`this->parameterValues<double>(Genome::ContainerPath{"hidden"})` gives the values of "hidden" and of
every container in it, in genome order. The adaption file addresses it under `containers` (section 3). A container's name is not empty and contains no `/`, which
separates the names of a path; two containers in one container have different names, and a container
without parameters is refused by `build()`. A label may span containers. The algorithms do not see the
containers: they adapt the parameters as those of every other genome.

### Bounded vs unbounded, and the normalized coordinate model

Geneva stores a floating-point parameter in a **normalized internal coordinate** (confined to the
centered unit interval `[-0.5, 0.5)` for a bounded parameter) and presents the user-visible **external**
value — the one your `evaluate()` sees via `parameterValues<T>()` — as its affine image. You never
deal with the internal coordinate directly; the model only changes how you think about two things:

- **Bounded vs unbounded is a single choice at build time.** A bounded parameter
  (`Genome::Bounds{lo, hi}`) has a hard `[lo, hi)` wall: a mutation that overshoots is folded back into
  range, and assigning an out-of-range external value (including exactly `upper`) **throws**. An
  unbounded parameter (`Genome::Unbounded{.init_range = {lo, hi}}`) has no wall — it may roam ℝ; its
  init range is only where a random start is drawn and the mutation scale (e.g. a neural-net weight
  seeded in `[-10,10]` may reach 200). It starts below half the largest number of its type: from a start
  or an init range beyond that a step could leave the type, and `build()` refuses it. The init range is
  also not so narrow that the start in units of its width passes that number (a start of 1e10 with the
  width 1e-300); `build()` refuses this too, and a wider init range helps. `.initRange(lo,
  hi)` narrows the init range of a bounded parameter to a part of its range (a start near a known
  region, inside a wide wall); on an unbounded parameter it is refused, because the init range already
  says it.
- **Small values in a wide range are held coarsely.** The genome holds the position in the range, so the
  steps of a parameter have the size of the range's rounding, not of the value's: about 3e-8 of the range
  for a float, 6e-17 for a double. A float in `[0, 1e6)` moves in steps of about 0.03 near 0, and a start of
  0.01 is read as 0. For a quantity that spans many decades -- a rate, a concentration -- make its logarithm
  the parameter (`Genome::Bounds{-6., 6.}` and `std::pow(10., x)` in `evaluate()`), which also lets the
  search treat every decade alike. A start value that reads back with a relative change above 0.1 % is
  warned about, once per genome structure.
- **Mutation magnitudes are fractions of the parameter's range.** The Gauss σ (and σ-bounds), the
  GD/CGD finite step and the PSO velocity fraction are dimensionless fractions of the range: `σ = 0.1`
  means "10% of this parameter's range" for *every* parameter and *every* problem, so re-ranging a
  parameter never requires re-tuning its σ. Rates and probabilities (`sigma_sigma`,
  `adaption_probability`, ACO `xi`)
  are dimensionless and unaffected.

## 3. How the parameters change: an adaption file, or a configuration in code

How the parameters change is configured **per optimization algorithm**, never by the problem: the
genome knows nothing of it, so that one problem runs under every algorithm. An adapting algorithm (the
EA) takes it from an **adaption file**, named with the algorithm (`-a`, the key `algorithms` of
`GOptimizer.json`, or `go.addAlgorithm("ea", OA::GAlgorithmFiles{{"adaption", "mut.json"}})`):

```
-a "ea(adaption=./mut.json, settings=./ea.json),nm"
```

The file gives rules, not group positions; they are resolved for the genome the algorithm meets at
the start of its run (`OA::GAdaptionRules`):

```json
{
  "defaults": {
    "double": { "sigma": { "value": 0.1 }, "sigma_sigma": { "value": "auto" } },
    "int32":  { "adaptor": { "value": "flip" }, "adaption_probability": { "value": 0.1 } },
    "bool":   { "adaption_probability": { "value": 0.05 } }
  },
  "labels": {
    "position": { "sigma": { "value": 0.11 }, "adaption_probability": { "value": 0.0041 } }
  },
  "max_unsuccessful_adaptions": { "value": 1000 },
  "max_retries_until_valid": { "value": 10 }
}
```

`defaults` holds an entry per value type (`double`, `float`, `int32`, `bool`), `containers` one per
container path (section 2; the entry applies to the container and to those it holds), `labels` one per
label of the genome; a group takes the defaults of its type, overridden by the entries of its
containers from the outermost to its own, and those by the entry of its label. An entry
names its adaptor (`gauss` or `bigauss` for floating-point groups, `gauss` or `flip` for int32 groups,
`flip` for bool groups; without one `gauss`, or `flip` for bool groups) and its numbers under the
field names of the adaptor's settings aggregate (below). What the file leaves out is the library
default; an unknown key is refused with the nearest one, a label or a container the genome does not
have when the run starts. The files Geneva ships for its individuals lie in `libs/geneva/adaption/`
(installed into
`adaption/` below the data prefix).

In code, the same numbers go into the settings aggregates -- `GaussSettings`, `BiGaussSettings`,
`Int32GaussSettings`, `FlipSettings`, each field with the library default as its initializer -- on a
`GAdaptionConfig` built from the genome's structure, by group index, label or container
(`forContainer("hidden")`). The snippet configures
the problem of section 2's builder tour (`GBuilderTour`), which has int32 and bool groups besides the doubles:

<!-- compiled: libs/geneva/docprograms/guide/guide_sections.cpp [guide-adaption] -->
```cpp
GBuilderTour const proto;                                       // a prototype (section 2)
auto cfg = OA::makeAdaptionConfig(proto);
cfg.groupDouble(0).gauss({.sigma = 0.5, .max_sigma = 2.});      // Gauss; rest keeps defaults
cfg.groupInt32(0).int32Gauss({.sigma = 0.5, .max_sigma = 2.});  // integer Gaussian
cfg.groupBool(0).flip({.adaption_probability = 1.});            // bit-flip
cfg.forLabel("position").gauss({.sigma = 0.3, .sigma_sigma = 0.4}); // configure by label
```

The self-adaption rate of a step width (`sigma_sigma`, and `sigma_sigma1`, `sigma_sigma2`,
`sigma_delta` of `biGauss()`) is given as a number, which every algorithm that self-adapts per group
uses as written, or left to the algorithm with `OA::AUTOMATIC` (`"auto"` in a file): the EA's default
step control `SELF_ADAPT_SCALED` then chooses a rate scaled with the number of parameters, every other
case 0.2, and the start of a run states the value chosen. Parameters that differ in sensitivity get step
widths of their own with `.separateGroups()`, or a group for each kind; with automatic rates the EA then
learns each width from the steps taken. The automatic `min_sigma`, 1e-6 of the range, limits how close
the search comes to an optimum; a parameter far more sensitive than the others may need a smaller one (say
1e-9). A float resolves about 6e-8 of its range, so there nothing is gained below 1e-7.

The probability that a value changes (`adaption_probability`) is automatic by default as well, except for
`biGauss()`: 1 for double and float groups, and 1/n for int32 and bool groups. Here n counts the adapted int32
and bool values of the genome whose probability is automatic, over all groups of both types; fixed ones,
floating-point values and groups with a number of their own do not count. One of these values then changes per
child on average, whatever their number, so that a child keeps most of what its parent has right. The start of
a run states the value. If a group's `min_adaption_probability` or `max_adaption_probability` does not allow
it, the nearer bound is used.

With an `adaption_probability_rate` above 0 (the default is 0) the probability adapts itself from its start
value. This corrects a start value that is too high; in our measurements it did not help a search out of a
stagnation, in which the probability falls rather than rises. Its lower bound `min_adaption_probability` is
automatic by default: 0.1/n, n the number of adapted values of the kind (int32 and bool together, double and
float together) whose probability is automatic or adapts itself. A bound that is given is used as written;
with a given 0 the start of a run warns, since the probability can then fall to nothing.

`makeAdaptionConfig(genome)` returns a `GAdaptionConfig` sized to the genome's groups; an algorithm
and `GStandaloneAdaptor` take a copy of it. The config is validated against the genome (`checkConsistency`) when it is adopted, and it must give
every active group an adaptor: a group left without one is refused at the start, naming the group and
both ways out -- an adaptor, or `.fixed()` in the builder (`.adaptionMode(AdaptionMode::NEVER)` on the
configuration) for a group meant to stay fixed.

## 4. Giving the configuration to the algorithm

None is needed: an adapting algorithm that is given none derives the default (section 5). To give
one:

- **An adaption file** -- named with the algorithm (section 3); the way for a program driven by its
  command line or its files, and for a problem loaded as a module.
- **A configuration in code** -- `oa_ptr->setAdaptionConfig(cfg);` on an algorithm object configured
  in `main()` (`go.addAlgorithm(oa_ptr)`), or `oa_ptr->setAdaptionRules(...)` with the rules of a
  file. The one given last counts.
- **Self-driven adaption (no OA)** — to adapt a genome outside an algorithm:
  <!-- compiled: libs/geneva/docprograms/guide/guide_sections.cpp [guide-standalone] -->
  ```cpp
  OA::GStandaloneAdaptor adaptor(genome, cfg);
  adaptor.adapt(genome);                              // mutates in place
  ```

The program's `main()` hands Geneva to courtier's launcher, which owns the command line, the
consumer and the role of the process; the optimization runs on the submitter only, in a function
the program gives it:
<!-- compiled: libs/geneva/docprograms/guide/MyOptimizer.cpp [guide-main] -->
```cpp
int main(int argc, char **argv) {
    return Gem::Geneva::runOptimization(argc, argv, {.optimize = [](GOptimizer &go) {
        auto const factory =                                       // the problem of section 6
            std::make_shared<Genome::GIndividualFactoryT<GMyProblem>>();
        go.registerContentCreator(factory);
        auto const best = go.optimize().getBestGlobalIndividual<GMyProblem>();
        return 0;
    }});
}
```
An individual known to be good is given as a seed beside the content creator, `go.push_back(seed)`:
it stands first and unchanged in the start population, and the content creator fills the rest.
Without a content creator the algorithm fills its population from the seeds. Individuals are given
to GOptimizer only; an algorithm object that carries individuals is refused by `addAlgorithm()`.
GOptimizer is no container: the results of a run come from `getBestGlobalIndividual(s)()`.

A program that sets something on the launcher first (a consumer chosen in code, a module path, the
item processor of a client) builds Geneva's description and the launcher itself, the long form of
`libs/geneva/examples/01-getting-started/paraboloid-2d`.

An error the program does not handle -- a configuration file that cannot be applied, say -- ends
the program with its message and the exit code 1, also under MPI, where `mpirun` then ends the
whole job: Geneva's description (`GOptimizationDescription`, built by `runOptimization()`) installs
`Gem::Common::installFatalReport()` (`common/GFatalReport.hpp`) as the terminate handler. A
program without it calls it in the first line of `main()`.

## 5. Adapting without a config: the default is derived, and said so

An adapting algorithm (the EA, or a loaded one deriving from `GParentChildAlgorithm`) that has **no**
adaption configuration from any of the ways above derives one from the genome, `OA::defaultAdaptionConfig(genome)`: a
Gauss adaptor on every floating-point group, an integer Gauss adaptor on every int32 group and a flip
adaptor on every bool group, with the library defaults (sigma 0.1 of the range, the probability
of n integers and bools 1/n, the other values those of `GaussSettings` and `FlipSettings`) and
automatic self-adaption rates (section 3); a group built with `.fixed()` stays fixed.
It logs at the start of its run that it does so. The same function with numbers of one's own (a
`GaussSettings` and a `FlipSettings`) is a quick way to a configuration for an algorithm object:

<!-- compiled: libs/geneva/docprograms/guide/guide_sections.cpp [guide-defaults] -->
```cpp
auto const ea = std::make_shared<OA::GEvolutionaryAlgorithm>();
ea->setAdaptionConfig(OA::defaultAdaptionConfig(proto, {.sigma = 0.3}));
go.addAlgorithm(ea);
```

## Why this split?

The genome is pure data (structure + values + fitness); the same problem can be optimized by EA, GSA,
swarm, gradient descent or a parameter scan without changing the individual, because the mutation
strategy is the algorithm's concern, authored on its own config. This is what makes a Geneva
individual transport-cheap (a flat genome with a shared, immutable layout) and lets one problem
definition run serially, multi-threaded, over MPI or via websockets unchanged.

## 6. Packaging a problem: compiled in, or loaded at runtime

A problem can reach an optimizer two ways, and one individual can be packaged **both** ways at once
from a single source:

- **Compiled in** — your program `#include`s the individual and constructs it (`new GMyProblem(...)` /
  `GOptimizer::registerContentCreator`). This is the classic path and always available.
- **Loaded at runtime** — the individual is a shared object (`libMyProblem.so`) that the generic
  optimizer `dlopen`s on request (`--individual path/to/libMyProblem.so`), reads its config, and runs.
  This is the model Geneva ships and defaults to; the shipped library itself contains **no** concrete
  problem individuals.

### What a loadable individual needs

To be built by the generic factory (and thus loadable), the individual is a **config-driven**
flat individual — it supplies the static hooks `GIndividualFactoryT<derived_type>` calls (see the class comment
of `GIndividualFactoryT.hpp` and the `GFunctionIndividual` / `GLineFitIndividual` examples):

- a public default constructor,
- a nested `struct Config` holding the configurable values, whose `static auto keys()` names
  each key once (`Gem::Common::setting(key, &Config::member, comment)`, common/GSettings.hpp) and
  whose optional `check()` refuses values that do not fit,
- `static GGenomeData buildGenome(const Config&)` — builds the structure-only genome,
- optionally `static void applyConfig(derived_type&, const Config&)`, called for every individual the
  factory makes. Without a start value in the genome all of them start in the middle of the range; a call
  of `randomInit(ActivityMode::ADAPTED)` here spreads them over it.

How the parameters change is no part of the individual: it ships an adaption file beside it, which
the user names with the algorithm (section 3).

**External data is no obstacle.** A loaded `.so` runs in the host process with full, unsandboxed
runtime access: name the resource (data file, URL, database, helper program) in `Config`, and open it
in `buildGenome`/`applyConfig`. Data need not be resident — a large-data individual keeps a file
handle or memory-map as a member and streams in `evaluate()`; `GLineFitIndividual` reads its
`(x,y)` points from a config-named file, `GExternalEvaluatorIndividual` launches an external evaluator.
`--update_configs` makes an individual, too, so both hooks run then; one that writes files or starts
something asks `Gem::Common::GParserBuilder::updateInPlace()` first.

### The module "glue" translation unit

The individual registers itself for checkpoints and the network, as a compiled-in one does: `GGenomeT`
registers it under its `class_name` when the module is loaded. A module's glue may also carry the line
`GEM_REGISTER_ARCHIVABLE(GMyProblem)` (`weft/GArchivePolymorphic.hpp`); for a class derived from
`GGenomeT` it registers the same tag and changes nothing. That line is meant for modules only; a class of
a program does not write it.

The module adds one small **glue** TU carrying the fixed entry point the loader resolves via `dlsym`:

<!-- compiled: libs/geneva/docprograms/guide/MyProblemModule.cpp [guide-module-glue] -->
```cpp
#include <boost/config.hpp>                     // BOOST_SYMBOL_EXPORT
#include "common/GModuleManifest.hpp"           // GemModuleManifest
#include "geneva/genome/GIndividualFactoryT.hpp"
#include "geneva/genome/GIndividualModule.hpp"  // Gem::Geneva::individualManifest<>
#include "GMyProblem.hpp"

extern "C" BOOST_SYMBOL_EXPORT const GemModuleManifest *gem_module_manifest();
extern "C" BOOST_SYMBOL_EXPORT const GemModuleManifest *gem_module_manifest() {
    return Gem::Geneva::individualManifest<Gem::Geneva::Genome::GIndividualFactoryT<GMyProblem>>();
}
```

The `extern "C"` wrapper is the only irreducible boilerplate — its symbol name is fixed for the loader,
so no template can synthesize it. Everything else is the typed `individualManifest<>` helper, which
stamps the module's toolchain-compatibility fingerprint and its module-ABI version (both validated before
any C++ contribution runs) and one INDIVIDUAL contribution. The factory reads `./config/<class_name>.json`
(written with the individual's defaults if absent), as `GIndividualFactoryT<GMyProblem>()` does in a
program, and the module is named after the `class_name`; `individualManifest<Factory,
"./config/other.json", "OtherName">()` names another file and name.

### Declaring the package in CMake

`GENEVA_DECLARE_MODULE` packages the individual — it compiles the sources you list into the right
target types and **never modifies or generates any C++**:

<!-- compiled: libs/geneva/docprograms/guide/CMakeLists.txt [guide-declare-individual] -->
```cmake
GENEVA_DECLARE_MODULE(MyProblem
    MODE    both                       # load | compile | both
    SOURCES GMyProblem.cpp             # the individual (class + its archive tag); into both targets
    GLUE    MyProblemModule.cpp)       # the glue TU above; into the module .so ONLY
```

- `MODE compile` / `both` builds an **object library** `MyProblem-obj` that a compile-in consumer
  links (so the individual's registration for checkpoints and the network is never stripped).
- `MODE load` / `both` builds the module `libMyProblem.so` (object files + the `GLUE` translation unit), linking
  **no** Geneva libraries — their symbols resolve from the host at load time.
- `GLUE` goes into the module only: the manifest symbol name is fixed, so a compile-in binary that
  links two individuals must not contain two copies of it.

**The one hard rule:** a single *process* must never both compile-in and load the same individual — Geneva
allows exactly one optimization problem per process and refuses the second claim, naming both sources. (The
same `.cpp` compiled into several *separate* binaries is fine; each is its own process.)

See `examples/06-modules/loadable-individual/` for the end-to-end reference: a loadable problem
`.so`, run by the installed generic optimizer `geneva-optimize --individual ./libMyProblem.so`, and
the CTest that doubles as the single-process-singleton proof. To ship
an *optimization algorithm* rather than a problem, `examples/06-modules/loadable-oa/README.md` is
the same story one layer up.

### Stamping a program with its build

A server of the networked consumers greets each client with the commit of Geneva and the identity
of the user's program; a client whose program has another identity ends instead of computing with
other code. A program gets its identity from one line of CMake per executable:

<!-- compiled: libs/geneva/docprograms/guide/CMakeLists.txt [guide-stamp] -->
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

<!-- compiled: libs/geneva/docprograms/guide/CMakeLists.txt [guide-stamp-identity] -->
```cmake
GEM_STAMP_PROGRAM(MyOptimizer IDENTITY "release-7-float")
```

Example cuda-worker (`GCUDAWorker`) stamps its float or double build in this way.

## 7. Evaluating a whole batch at once: the batch consumer

Some evaluations are cheaper for a whole population at once than one individual at a time: a kernel
on a GPU, code that the compiler vectorizes over many candidates, an external program whose start
costs more than one evaluation. The batch consumer (`--consumer batch`) gives each round of the
optimizer's work to an **evaluation backend** in one call. `evaluate()` stays the one definition of
the fitness; the batch path must give the same results, and a CPU run (`--consumer threads`) still
uses `evaluate()`.

Two parts work together:

- **A marshaller** packs the individuals of a batch into one buffer of parameters (`pack()`) and
  hands each its results (`unpack()`). For a problem built with `GGenomeBuilder`
  `Gem::Geneva::GGenomeMarshallerT<double>` (or `<float>`) is all it needs: a row of the buffer is
  the genome's parameters of that type, in genome order. A problem whose backend needs more derives
  from it: `problemConstants()` adds data the backend reads besides the rows (a target image, say),
  and `packedContainers()` names containers (section 2) that a row holds, each contiguous and in
  that order; `containerTable()` tells the backend where each lies, so that a kernel finds its parts
  by container rather than by a length formula (constants that carry the table are static only if
  the layout stays the same for the run; a change of layout under static constants is refused). The
  problem registers its marshaller with `Gem::Courtier::Batch::registerMarshaller<m>()` before its
  launcher runs, or contributes it from a module (`marshallerManifest<m>()`).
- **A backend** evaluates the packed batch. It is chosen by its name in the key `backend` of
  `config/GBatchConsumer.json`. Geneva ships `cuda` (a kernel compiled at run time, with the CUDA
  toolkit; `config/GCUDABackend.json`) and `program` (an external program, one call per batch; the
  documents of `docs/external-program.md`, `config/GProgramBackend.json`).

A backend of one's own implements `GEvaluationBackendIT<scalar>`: `initialize()` once before the
first batch, `evaluate()` for every batch, `name()` for messages. It reads the rows of
`batch.parameters` (`batch.n_items` rows of `batch.dim` values) and writes `batch.n_results` results
per item, or the reason it could not evaluate an item into `batch.failures`; it never sees an
individual. This one computes the parabola on the CPU (`libs/geneva/docprograms/own_backend.cpp`):

<!-- compiled: libs/geneva/docprograms/own_backend.cpp [own-backend] -->
```cpp
/**
 * An evaluation backend of one's own: the parabola's fitness of every row of a packed batch, on
 * the CPU. Four partial sums are independent of each other, so the compiler computes them with
 * vector instructions, several at once.
 */
class GVectorParabolaBackend final : public Batch::GEvaluationBackendIT<double> {
public:
    /** Nothing to prepare: no configuration file, no device */
    void initialize(const Batch::GMarshallerBase & /*marshaller*/) override { /* nothing */
    }

    /** The sum of squares of every row; a row with a value that is not finite is not evaluated */
    void evaluate(const Batch::BatchView<double> &batch) override {
        Gem::Common::checkThat(
            batch.n_results == 1,
            "vector-parabola computes one result per item, the problem asks for ",
            batch.n_results
        );
        for(std::size_t i = 0; i < batch.n_items; ++i) {
            const std::span<const double> row = batch.parameters.subspan(i * batch.dim, batch.dim);
            std::array<double, 4> part{};
            for(std::size_t j = 0; j < row.size(); ++j) {
                part[j % 4] += row[j] * row[j];
            }
            const double sum = (part[0] + part[1]) + (part[2] + part[3]);
            if(not std::isfinite(sum)) {
                batch.failures[i] = "the sum of squares is not finite";
                continue;
            }
            batch.results[i * batch.n_results] = sum;
        }
    }

    [[nodiscard]] std::string name() const override {
        return "vector-parabola";
    }
};
```

The program registers the marshaller and the backend under a name, names the backend in the batch
consumer's file, and builds its consumer:

<!-- compiled: libs/geneva/docprograms/own_backend.cpp [own-backend-register] -->
```cpp
// The problem's marshaller and the backend, registered under the name the batch consumer's
// configuration file names
Batch::registerMarshaller<GGenomeMarshallerT<double>>();
Batch::registerBackend<GVectorParabolaBackend>("vector-parabola");
std::filesystem::create_directories("config");
std::ofstream(std::string(Gem::Courtier::BATCH_CONSUMER_CONFIG_FILE))
    << R"({ "backend": { "value": "vector-parabola" } })" << '\n';
Gem::Courtier::buildConsumer<Genome::GGenome>(
    Gem::Courtier::ConsumerSpec{.mnemonic = "batch"},
    consumerModules()
);
```

A program that runs through the launcher passes `--consumer batch` instead of building the consumer.
A backend with settings reads a configuration file of its own in `initialize()` and writes it with
its defaults in `materializeConfigFile()`, which `--update_configs` calls for every registered
backend. A module contributes a backend with `backendManifest<b>()` (the kind `"courtier.backend"`),
loaded with `--module` like any other. Before a run relies on a backend, the test kit
`geneva/testing/GBatchParityTests.hpp` (`checkBatchParity<T>()`) checks it: it packs random
individuals, evaluates them with the backend and compares each result with `evaluate()` within a
tolerance the test states. Example `05-gpu/cuda-worker` (the Mona Lisa problem) shows a marshaller
with problem constants and packed containers for its CUDA kernel.
