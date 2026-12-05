# loadable-oa — a runtime-loadable optimization algorithm (OA module)

This example is the reference for authoring an **optimization algorithm** that Geneva loads at runtime, so
a new algorithm can be shipped and used **without recompiling Geneva or the optimizer**. It is the algorithm
analogue of example loadable-individual (a loadable problem) and has two artifacts:

- **`libGRandomSearch.so`** — the algorithm (a random search), built as a shared object.
- **`GLoadableOAOptimizer`** — a generic optimizer with **no algorithm compiled in**; it loads one at
  runtime via `--module` and then selects it by its mnemonic.

## Run it

```bash
# from this example's build directory (so ./config/GOptimizer.json is found):
./GLoadableOAOptimizer --module ./libGRandomSearch.so --optimization_algorithms rsearch
```

`--module` is repeatable, and a module's algorithms are loaded *before* the option surface is built, so
`rsearch` appears in `--help` and contributes its own command-line options exactly as a built-in does. Use
`--module` for algorithms and `--individual` for the optimization problem: naming an algorithm module with
`--individual` is refused by name.

## How to make your OWN loadable algorithm

1. **Write the algorithm** (`GRandomSearch.hpp/.cpp`). Nothing about it is module-specific — the same
   class could be compiled into Geneva. It states its identity once, on itself, exactly as Geneva's
   built-in algorithms do: `class_name`, the clear-text `oa_algorithm_name` and `oa_mnemonic`, the
   mnemonic users will type. Its individuals need nothing beyond their position in the population, so it
   names the library's traits with `using personality_traits_type = GPositionPersonalityTraits;`. An
   algorithm whose individuals carry more per-individual state names a traits class of its own there,
   derived from `GPositionPersonalityTraits` (the library stamps each individual's position into it),
   and registers that class next to the algorithm.

   If the algorithm carries a state from one iteration to the next (velocities, an archive, a step
   size), that state goes into its member list, so a checkpoint holds it, and its starting value is built
   in an override of `initRunState_()`: the setup calls it for a new run and never for a run resumed from
   a checkpoint. `init()` holds what every start needs. The random search keeps nothing between
   iterations, so it overrides neither.

2. **Add one translation unit** (`GRandomSearchModule.cpp`) with the serialization registrations and the
   manifest entry point. There is no factory to write: for almost every algorithm the factory *is* the
   `GOptimizationAlgorithmFactoryT` scaffold instantiated for it, written straight into the manifest call —
   the scaffold generates the config path, `getMnemonic()`, `getAlgorithmName()`, `getObject_()` and the
   constructors, and a factory **is** the provider Geneva's algorithm store holds, so nothing wraps it:

   ```cpp
   #include "weft/GArchivePolymorphic.hpp"
   #include "geneva/oa/GOAModule.hpp"
   #include "geneva/oa/GOptimizationAlgorithmFactoryT.hpp"
   #include "GMyAlgorithm.hpp"

   GEM_REGISTER_ARCHIVABLE(GMyAlgorithm)  // the checkpoint tag of the algorithm

   extern "C" BOOST_SYMBOL_EXPORT const GemModuleManifest *gem_module_manifest() {
       return Gem::Geneva::oaManifest<
           Gem::Geneva::OptimizationAlgorithms::GOptimizationAlgorithmFactoryT<GMyAlgorithm>,
           "myalg">();  // the algorithm's oa_mnemonic
   }
   ```

   Write a factory class of your own — deriving from that instantiation — only if your algorithm needs more
   of its factory, a `configureProduct_()` step for instance.

   The `extern "C"` `gem_module_manifest()` is the only irreducible boilerplate (the loader resolves this
   fixed, unmangled symbol via `dlsym`); everything else is the typed helper
   `Gem::Geneva::oaManifest<Factory, Name>()`, whose `Name` is the algorithm's mnemonic (`oa_mnemonic`; a
   module whose factory gives another one is refused). It builds the manifest: the **toolchain-compatibility
   fingerprint** (`GemCompat`) and the **module-ABI stamp** (`GEM_MODULE_ABI_VERSION`), both validated
   by the loader before anything else is touched, plus one **OA contribution** whose thunk hands the loader
   your factory. The registrations are the same ones a compiled-in algorithm needs, so a checkpoint written
   with the module loaded resumes with it loaded.

3. **Package it** with `GENEVA_DECLARE_INDIVIDUAL(... MODE load SOURCES ... GLUE ...)` (see `CMakeLists.txt`
   — the helper is kind-agnostic).
   The module links **none** of the Geneva libraries: it needs only their headers and resolves their symbols
   from the host process at load time.

That is the entire author-facing surface. A loaded algorithm joins the store the way Geneva's own algorithms
do (`Gem::Geneva::registerOptimizationAlgorithm()`, from `GInitializerT`): its factory, under its mnemonic,
once; the module loader adds the checks every store kind of module gets (the stated name is the mnemonic,
the name is free, module and program share the store).

## What the mechanism guarantees

- **No shadowing.** A module whose algorithm claims a mnemonic a built-in or another module already holds
  is refused, naming the mnemonic. Pick a distinct one.
- **Load-time safety.** A module built with a different compiler / standard library / Boost / build mode /
  Geneva version, or against a different module ABI, is rejected before any of its C++ is touched, with a
  message naming the offending axis. So are a shared object that is not a Geneva module, a manifest that
  advertises nothing, a contribution without its factory entry point, and a contribution of a kind this
  Geneva cannot serve. **A failed load is never silent.**
- **One process, one symbol namespace.** The module is loaded `RTLD_GLOBAL | RTLD_NOW`, so it shares the
  host's singletons and its serialization registry — the loaded algorithm submits through the same process
  consumer as everything else — and every symbol it needs is resolved eagerly, at load, rather than
  surfacing as a crash mid-run.
