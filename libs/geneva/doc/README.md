# geneva/doc

Per-library documentation directory for the **Geneva** library
(the largest of the six; core optimisation: `GOptimizer` driver, the flat
`GGenome` model with OA-owned adaption configs, the optimisation
algorithms -- EA, swarm, CGD, Nelder-Mead, parameter scan, ACO,
PSO, generalized simulated annealing, sepCMA-ES, the meta-EA -- per-category
`GCommonInterfaceT<Root>` CRTP roots, individuals, pluggable monitors;
the reusable problem definitions included).

## Building the docs

```sh
cd /your/build && make doc-geneva      # this library only
cd /your/build && make doc             # all libraries (aggregator)
```

`doc-geneva` automatically depends on `doc-weft`, `doc-common`, `doc-hap`,
`doc-dietrich` and `doc-courtier` so all five upstream tag files exist for
cross-references.

## Output location

Generated HTML / XML / tag files land in the **build tree**:

```
<build>/libs/geneva/doc/
    Doxyfile         configured from CMakeModules/Doxyfile.in
    geneva.tag       Doxygen tag file (no downstream consumer in-tree;
                     handy for external projects that build against the
                     installed Geneva and want cross-refs into the docs)
    html/            browsable HTML reference
    xml/             XML for downstream tooling
```

## What lives here

- `CMakeLists.txt`  -- registers the `doc-geneva` target and its
                       `doc-weft` + `doc-common` + `doc-hap` +
                       `doc-dietrich` + `doc-courtier` dependencies
- `README.md`       -- this file

Reserved for future Geneva-library manuals: the `GOptimizer` workflow tutorial,
the algorithm-chaining example walkthrough, the per-category CRTP-roots
design note, the personality-traits dispatch model, the pluggable-monitor
extension guide, JSON config-file reference, etc.

## Settings notes

The Doxyfile is intentionally minimal: only keys that genuinely differ
from Doxygen's defaults are set. `WARN_AS_ERROR=NO` and
`WARN_IF_UNDOCUMENTED=NO`; doc-error warnings (`WARN_IF_DOC_ERROR=YES`)
still fire, and the test `DoxygenWarningsOnlyAllowed` fails on any that is
not on its allowed list.
