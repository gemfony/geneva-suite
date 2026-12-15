# common/doc

Per-library documentation directory for the **Common** library
(logging and recording, the concurrency building blocks, configuration
parsing, serialization helpers, helper functions, exception types).

## Building the docs

```sh
cd /your/build && make doc-common      # this library only
cd /your/build && make doc             # all libraries (aggregator)
```

`make doc` depends on `doc-weft`, `doc-common`, `doc-hap`, `doc-dietrich`,
`doc-courtier` and `doc-geneva` (per-lib `CMakeLists.txt` declares the dependencies so
Doxygen TAGFILES from upstream libs are available when downstream libs
are documented).

## Output location

Generated HTML / XML / tag files land in the **build tree**, not in the
source tree:

```
<build>/libs/common/doc/
    Doxyfile          configured from CMakeModules/Doxyfile.in
    common.tag        Doxygen tag file (for cross-links from the libraries above)
    html/             browsable HTML reference
    xml/              XML for downstream tooling (Sphinx + Exhale, etc.)
```

Common reads the tag file of Weft, the one library below it, so that its
documentation links to Weft's.

## What lives here

- `CMakeLists.txt`  -- registers the `doc-common` target
- `README.md`       -- this file

Reserved for future Common-library manuals and design notes (markdown,
images, design diagrams).

## Settings notes

The Doxyfile is intentionally minimal: only keys that genuinely differ
from Doxygen's defaults are set. `WARN_AS_ERROR=NO` and
`WARN_IF_UNDOCUMENTED=NO` because Geneva is not fully Doxygenised yet --
focused doc-error warnings still fire.
