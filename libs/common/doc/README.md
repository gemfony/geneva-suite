# common/doc

Per-library documentation directory for the **Common** library
(logging and recording, the concurrency building blocks, configuration
parsing, serialization helpers, helper functions, exception types).

## Building the docs

```sh
cd /your/build && make doc-common      # this library only
cd /your/build && make doc             # all libraries (aggregator)
```

`make doc` builds the documentation of every library, each after that of the
libraries it builds on, whose Doxygen tag files it reads.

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

- `README.md` -- this file (the target `doc-common` is declared by `GEM_ADD_LIBRARY`,
  `CMakeModules/GemLibraries.cmake`)

Reserved for future Common-library manuals and design notes (markdown,
images, design diagrams).

## Settings notes

The Doxyfile is intentionally minimal: only keys that genuinely differ
from Doxygen's defaults are set. `WARN_AS_ERROR=NO` and
`WARN_IF_UNDOCUMENTED=NO` because Geneva is not fully Doxygenised yet --
focused doc-error warnings still fire.
