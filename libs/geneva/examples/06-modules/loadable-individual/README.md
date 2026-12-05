# loadable-individual — a runtime-loadable optimization problem (individual module)

This example shows how to express an optimization problem as a **runtime-loadable module**, so Geneva can
run a new problem **without being recompiled**. Its one artifact is **`libGLoadableParaboloid.so`** — the
problem (an *n*-dimensional paraboloid), built as a shared object. It is run by **`geneva-optimize`**,
Geneva's generic optimizer, installed into `<prefix>/bin` (in the build tree:
`libs/geneva/apps/geneva-optimize/`), which has **no problem compiled in** and loads one at runtime via
`--individual`.

## Run it

```bash
# from a working directory of your own (the configuration files are written to ./config there):
geneva-optimize --individual /path/to/libGLoadableParaboloid.so
```

You can also point at the module from the config file instead of the command line — set
`individual_module_path` in `config/GOptimizer.json` (the `--individual` option overrides it).

Because a Geneva server and client are the **same program** launched with different options, a networked run
just needs the same `.so` present on every node (already there on a shared HPC filesystem; staged next to
the binary in the cloud):

```bash
# server
geneva-optimize --individual ./libGLoadableParaboloid.so --consumer beast
# worker
geneva-optimize --individual ./libGLoadableParaboloid.so --consumer beast --client
```

## How to make your OWN loadable individual

1. **Write an ordinary Geneva flat individual** (`GLoadableParaboloid.hpp` here). Nothing about it is
   module-specific — the same class could be compiled in. It supplies the usual config-driven hooks
   (`Config` with its `keys()`, `buildGenome`, `evaluate`, `serialize`). How its parameters change
   is no part of it: the algorithm takes that from an adaption file, here
   `-a "ea(adaption=GLoadableParaboloidAdaption.json)"`.

2. **Add one translation unit** (`GLoadableParaboloidModule.cpp`) with exactly two registrations:

   ```cpp
   #include "geneva/genome/GIndividualFactoryT.hpp"
   #include "geneva/genome/GIndividualModule.hpp"
   #include "weft/GArchivePolymorphic.hpp"
   #include "MyProblem.hpp"

   GEM_REGISTER_ARCHIVABLE(MyProblem)                                // wire / checkpoint tag

   extern "C" BOOST_SYMBOL_EXPORT const GemModuleManifest *gem_module_manifest() {
       return Gem::Geneva::individualManifest<Gem::Geneva::Genome::GIndividualFactoryT<MyProblem>>();
   }
   ```

   The `extern "C"` `gem_module_manifest()` is the only irreducible boilerplate (the loader resolves this
   fixed, unmangled symbol via `dlsym`); everything else is the typed helper
   `Gem::Geneva::individualManifest<Factory>()` — no Geneva macro. It builds the module
   manifest: the **toolchain-compatibility fingerprint** (`GemCompat`) and the **module-ABI stamp**, both
   of which the loader validates before it touches anything else, plus one **individual contribution** whose
   factory reads `./config/<class_name>.json` (auto-created with the individual's defaults if absent); the
   module is named after the `class_name`. Another file and name can be given:
   `individualManifest<Factory, "./config/other.json", "OtherName">()`.
   The individual registers itself for the wire and checkpoints under its `class_name` (it derives from
   `GGenomeT`), as a compiled-in one does. The `GEM_REGISTER_ARCHIVABLE` line a module's glue may carry
   registers the same tag; it is meant for modules only.

3. **Package it** with `GENEVA_ADD_INDIVIDUAL_MODULE(<target> <glue.cpp>)` (see `CMakeLists.txt`; use
   `GENEVA_DECLARE_INDIVIDUAL(... MODE both ...)` instead when the same individual is also to be
   compiled in). The module
   links **none** of the Geneva libraries — it needs only their headers, and resolves their symbols from the
   host process at load time.

That is the entire author-facing surface.

## What the mechanism guarantees

- **Exactly one problem per process.** Compiling an individual in *and* passing `--individual` (or passing
  two modules) is a hard error naming both sources. Providing none is a clear error listing the three ways
  to supply a problem.
- **Version safety.** A module that does not fit is **rejected at load**, before any individual is
  constructed, with a message naming what is wrong: a different compiler / standard library / Boost /
  build mode / Geneva version (the `GemCompat` fingerprint, matched axis by axis), or a different module
  ABI (`GEM_MODULE_ABI_VERSION`). A shared object that is not a Geneva module at all, a manifest that
  advertises nothing, and a contribution of a kind this Geneva cannot serve are refused the same way — a
  failed load is never silent. (Boost.DLL itself performs no compatibility check; these gates are Geneva's.)
- **Checkpoints.** A checkpoint stores the concrete individuals, so resuming one requires the **same**
  individual provided the same way (compiled in, or the same `--individual` module) that wrote it. Resuming
  without it fails with actionable guidance instead of an opaque deserialization error.
