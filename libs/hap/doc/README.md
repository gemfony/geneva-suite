# hap/doc

Per-library documentation directory for the **Hap** library
(random-number factory, `GRandomT` proxies, distribution wrappers, the
xoshiro256++ engine with its SIMD bulk refill, and the optional cuRAND
bulk refill `GCudaRNG`, built when the build setting `USECUDARNG` allows it).

## Building the docs

```sh
cd /your/build && make doc-hap         # this library only
cd /your/build && make doc             # all libraries (aggregator)
```

`doc-hap` automatically depends on `doc-weft` and `doc-common` so their tag
files exist when Doxygen processes Hap (enables cross-references into Weft's
and Common's HTML).

## Output location

Generated HTML / XML / tag files land in the **build tree**:

```
<build>/libs/hap/doc/
    Doxyfile          configured from CMakeModules/Doxyfile.in
    hap.tag           Doxygen tag file (for cross-links from the libraries above)
    html/             browsable HTML reference
    xml/              XML for downstream tooling
```

## What lives here

- `CMakeLists.txt`  -- registers the `doc-hap` target and its `doc-weft`
                       and `doc-common` dependencies
- `README.md`       -- this file

Reserved for future Hap-library manuals (e.g. an overview of the RNG
hierarchy, CUDA setup notes, distribution-wrapper extension guide).

## Settings notes

The Doxyfile is intentionally minimal: only keys that genuinely differ
from Doxygen's defaults are set. `WARN_AS_ERROR=NO` and
`WARN_IF_UNDOCUMENTED=NO` because Geneva is not fully Doxygenised yet.
