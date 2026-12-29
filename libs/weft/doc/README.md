# weft/doc

Per-library documentation directory for the **Weft** library
(the serialization engine: the intrusive and non-intrusive `serialize`
contract, the binary and JSON value codecs, the polymorphic-pointer
registry and dispatch, and Weft's own error type).

## Building the docs

```sh
cd /your/build && make doc-weft        # this library only
cd /your/build && make doc             # all libraries (aggregator)
```

Weft is the bottom layer of the collection, so `doc-weft` depends on no other
documentation target and reads no tag files. The documentation of every
library above it reads `weft.tag` and depends on `doc-weft`.

## Output location

Generated HTML / XML / tag files land in the **build tree**:

```
<build>/libs/weft/doc/
    Doxyfile          configured from CMakeModules/Doxyfile.in
    weft.tag          Doxygen tag file (for cross-links from the libraries above)
    html/             browsable HTML reference
    xml/              XML for downstream tooling
```

## What lives here

- `README.md` -- this file (the target `doc-weft` is declared by `GEM_ADD_LIBRARY`,
  `CMakeModules/GemLibraries.cmake`)

## Settings notes

The Doxyfile is intentionally minimal: only keys that genuinely differ
from Doxygen's defaults are set. `WARN_AS_ERROR=NO` and
`WARN_IF_UNDOCUMENTED=NO`; doc-error warnings (`WARN_IF_DOC_ERROR=YES`)
still fire, and the test `DoxygenWarningsOnlyAllowed` fails on any that is
not on its allowed list.
