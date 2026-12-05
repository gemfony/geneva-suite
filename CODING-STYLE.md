# Coding style — the single source of truth

This document is the **single source of truth** for how Geneva source code is written. It consolidates the
three artifacts that hold the style:

- [`.clang-format`](.clang-format) — mechanical layout (indentation, line length, brace placement, alignment).
- [`.clang-tidy`](.clang-tidy) — the semantic rules a formatter cannot see (naming, modern-C++ usage, and a
  large battery of correctness/performance checks).
- the manual chapter `arch-coding.tex` (in the separate `geneva-manual-revised` LaTeX repository).

The relationship is deliberate: **where a rule can be machine-checked, `.clang-format` / `.clang-tidy` remain
the mechanical enforcers** — run them and what they say goes. This document states the *intent*, shows the
*examples*, and records the rules the tools cannot express. The manual's coding-conventions chapter is
intended to be **derived from this file**, so the prose and code samples here are authoritative; if the manual
disagrees, this file wins and the manual is regenerated.

This complements [`DEVELOPMENT-INVARIANTS.md`](DEVELOPMENT-INVARIANTS.md) (architecture-level rules) — in
particular Inv 16 (write to the highest configured C++ standard), Inv 23 (a complete public API is the
contract), and the freeze of public names and configuration keys (§4.4).

> **Key points**
> 1. The house style is captured in `.clang-format` (layout) and `.clang-tidy` (naming, modernization,
>    correctness), both in the source-tree root; this file is their prose-and-examples single source of truth.
> 2. Run `clang-format` and `clang-tidy` on every file you touch before submitting — what they enforce is not
>    optional.
> 3. Identifiers follow a fixed scheme: `CamelCase` types, `camelBack` functions/methods, `snake_case` locals
>    and parameters, `snake_case` private/protected members with a trailing underscore, and template
>    parameters in `snake_case` ending in `_type` (a single capital letter allowed) or, for values, `UPPER_CASE`.
> 4. The code targets **C++23**: `std` sized integers, `noexcept`, `static_cast`, `#pragma once` and
>    `inline constexpr` replace their older Boost and preprocessor equivalents.
> 5. Documentation is written in Doxygen format; a few rules remain a matter of review rather than tooling.

## 1. Tooling

Before opening a pull request, run both tools over the files you have touched. The formatter rewrites layout
in place; the linter reports (and, with `-fix`, applies) the semantic rules.

```shell
# Re-flow layout in place, using the repository's .clang-format
clang-format -i path/to/GMyClass.cpp

# Run the semantic checks, using the build's compilation database
clang-tidy -p build path/to/GMyClass.cpp
```

`.clang-format` is based on the LLVM style, adjusted to Geneva's habits: a four-space indent with tabs never
used, a hundred-column limit, and constructor-initializer / inheritance lists broken one entry per line with a
leading comma (§5). `.clang-tidy` enables the `bugprone`, `clang-analyzer`, `concurrency`,
`cppcoreguidelines`, `modernize`, `performance`, `portability` and `readability` families, with a small set of
documented exceptions; the `cert` checks run under the names of those families, each under one name only. Its `HeaderFilterRegex` restricts warnings to Geneva's own headers, so noise from Boost
and the standard library does not drown out the signal.

The whole tree was formatted once with `.clang-format`; that commit is listed in `.git-blame-ignore-revs`, so
`git blame` can skip it once git is told to use the file:
`git config blame.ignoreRevsFile .git-blame-ignore-revs`.

The tree is kept formatted with clang-format 23, and the convention test `FormatClean` turns red on any file
under `libs/` that deviates (`ctest -R '^FormatClean$'` lists them). Formatters of different major versions lay
out the same code differently, so the test is registered only when configure finds a clang-format 23: set its
path as `CLANG_FORMAT` in `genevaConfig.gcfg` (the cache entry `GEM_CLANG_FORMAT`), or configure says why the
test is missing.

clang-tidy reports nothing for the tree either, and two guards keep it so. The convention test `TidyClean` (size
XL, run before a merge by `scripts/verify.sh`) runs clang-tidy 23 over every source under `libs/`, every finding
an error; `scripts/gate.sh` runs the same check before each commit on the sources a branch changed and those
that include a changed file. Both need `CLANG_TIDY` in `genevaConfig.gcfg` (the cache entry `GEM_CLANG_TIDY`) to
name a clang-tidy 23 with `run-clang-tidy` beside it, and a clang build, whose compile commands clang-tidy reads.

## 2. File layout

### 2.1 The license banner

Every source file — header, implementation or script — opens with the standard Geneva license banner. The
collection is released under the Apache License, version 2.0; the banner states as much, notes that individual
files may carry a different license, and points at the top-level `NOTICE` file for authorship:

```cpp
/********************************************************************************
 *
 * This file is part of the Geneva library collection. The following license
 * applies to this file:
 *
 * ------------------------------------------------------------------------------
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *    http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 * ------------------------------------------------------------------------------
 *
 * Note that other files in the Geneva library collection may use a different
 * license. Please see the licensing information in each file.
 *
 ********************************************************************************
 *
 * See the NOTICE file in the top-level directory of the Geneva library
 * collection for a list of contributors and copyright information.
 *
 ********************************************************************************/
```

### 2.2 Include protection and include order

Headers protect against multiple inclusion with `#pragma once`, placed immediately after the license banner.
The include-guard idiom (`#ifndef`/`#define`/`#endif`) is not used. Includes then follow
in clearly labelled groups — the global Geneva defines first, then standard-library headers, then Boost, then
Geneva's own headers — so a file's dependencies read at a glance:

```cpp
#pragma once

// Global checks, defines and includes needed for all of Geneva
#include "common/GGlobalDefines.hpp"

// Standard header files go here
#include <filesystem>
#include <string>

// Boost header files go here
#include <boost/json/value.hpp>

// Geneva header files go here
#include "common/GLogger.hpp"
```

**Carve-out — Catch2 test drivers.** Files under a library's `tests/`
tree follow the test-suite convention instead: the Catch2 headers may come first and
`common/GGlobalDefines.hpp` may be omitted — a test driver consumes the already-built library interface
rather than participating in it. The pattern is uniform across the test suites; do not "normalize" test
drivers to the library layout, and do not flag them for it in reviews.

### 2.3 File names and extensions

Header files use the extension `.hpp` and implementation files `.cpp`. A file is named after the principal
class it contains and, as a rule, holds only that one class — small helper classes and structs closely tied to
it being the usual exception. The name mirrors the class, so `GParserBuilder` lives in `GParserBuilder.hpp`
and `GParserBuilder.cpp`.

## 3. Documentation

Comments are written in Doxygen format, so a reference manual can be generated directly from the source. Every
file, class, free function, member function and data member should carry a comment.

A class is preceded by a description of its role; a member-function **declaration** in a header carries a
one-line `@brief`; a member-function **definition** carries a fuller description, documenting each parameter
with `@param` and the result with `@return`. Definitions are separated by a banner comment, which makes a long
implementation file easy to scan.

```cpp
/******************************************************************************/
/**
 * A description of the class's role goes here, before the class declaration.
 */
class GExample {
public:
    /** @brief The copy constructor */
    GExample(const GExample &);

    // ...
};

/******************************************************************************/
/**
 * Checks for equality with another GExample object.
 *
 * @param cp A constant reference to another GExample object
 * @return A boolean indicating whether both objects are equal
 */
bool GExample::operator==(const GExample &cp) const {
    // comparison code
}
```

A Doxygen comment of one line may be written `/// ...` above the entity or `///< ...` after it, as for a
variable or a constant. A comment of more than one line is a `/** ... */` block above the entity, laid out as
above: `/**` and `*/` on lines of their own, each line of text indented behind a ` * `. A run of `///` lines,
and a `///<` comment continued on the next line, are not used (test `MultiLineDocCommentsAreBlocks`). This
concerns Doxygen comments only; a `//` explanation of several lines inside a function body stays as it is.

```cpp
/// The default port of the server
constexpr unsigned short DEFAULT_PORT = 10000;
/**
 * How long a stopping server waits for its connections to end, after it has told every client that
 * the run has ended
 */
constexpr std::chrono::milliseconds STOP_GRACE{10'000};
```

A data member that is **not serialized** says so in its comment, beginning with `transient:` and the reason
(`///< transient: <why>` after the member, `/// transient: <why>` above it, or a `/** ... */` block above it
whose text begins with `transient:` when the reason takes more than one line), so a reader sees at once what
a checkpoint or the wire does not carry. Where the class has a member list (`localMembers_()`), that list
stays the one source of what is serialized, loaded and compared (Invariant 4); the comment explains a
member's absence from it, it does not replace it.

```cpp
std::unique_ptr<GThreadPool> pool_; ///< transient: a run-time resource, built on first use
```

A library's comments say what it offers. Who uses it, and how, is said in the comments of the using library,
so a comment does not go stale when a library above changes. The
layers are: weft at the bottom, common on weft; hap, dietrich and courtier on common; geneva on all of them.
An example that names a library above is written in the form "a user such as Geneva's ...":

```cpp
// Not this, in courtier:  "Geneva's algorithms reap them after each submission"
// but this:               "(a user such as Geneva's meta-optimization over a population of inner algorithms)"
```

A statement about the collection as a whole (its build, its version, its commit) is not such an example.

Comments explain the code as it is: what it does and why it must be so. They do not tell how the code
came about -- the review, package or plan step it came from, who decided it and when, what the code did
before or why it was changed. That history goes in the commit message of the change. A test's comment
says what behaviour the case pins, and may add one sentence on the failure it guards against, phrased as
behaviour ("a resumed run keeps its adaption configuration"), not as the story of a defect. An
invariant cited in a comment comes with its reason in words; its number alone explains nothing.

In the description of a setting, and in the header of a configuration file, a `;` is punctuation and a
line break is written as `\n`; a configuration file shows each line of the description as a comment line.

An empty body — common for an intentionally empty constructor — is marked as such rather than left blank, so
the emptiness reads as deliberate:

```cpp
explicit g_error_streamer(std::source_location const &loc = std::source_location::current())
    : where_and_when_(Gem::Common::timeAndPlace(loc)) { /* nothing */ }
```

## 4. Naming

Naming is the convention most thoroughly machine-enforced, through the `readability-identifier-naming` check.
Each kind of identifier has a fixed case:

| Entity | Case | Example |
|---|---|---|
| Class, struct, enum, union | `CamelCase` | `GParserBuilder` |
| Namespace (also an alias), concept | `CamelCase` | `Gem::Geneva`, `Genome`, `MPMCQueue` |
| Type or template template parameter | `snake_case` ending in `_type` | `archive_type`, `derived_type` |
| Type parameter without a specific role | a single capital letter, `s` for a pack | `T`, `U`, `F`, `Ts` |
| Non-type template parameter | `UPPER_CASE` | `N`, `N_DIM`, `CAP` |
| Function, method | `camelBack` | `setClientMode` |
| Free function with the prefix `gem_` | `snake_case` | `gem_module_manifest` |
| Parameter, local variable | `snake_case` | `client_mode` |
| Private / protected member | `snake_case_` (trailing underscore) | `client_mode_` |
| Public member (plain data structs) | `snake_case`, no trailing underscore | `probes_per_round` |
| Mutable global, static or `thread_local` variable (rare, §6) | `snake_case`, a `g_` / `t_` prefix allowed | `t_worker_pool` |
| Enum constant | `UPPER_CASE`, without the type's name (§4.7) | `AROUND_START` (of `ScanMode`) |
| Macro; a global / static / class constant or `constexpr` variable that holds a value | `UPPER_CASE` | `CONFIG_EMISSION_FLAG` |
| Type alias, typedef | unconstrained | `value_type` |

**Naming a new thing, in four questions:**

1. Is it a type? A `class` if it has behaviour, a `struct` if it is a plain value. The keyword decides the
   affixes (§4.3): a `class` begins with `G` (a class template ends with `T`, an interface with `I`); a
   `struct` carries none, a struct template included.
2. Is it a function? A property is read by its name and written with `set` (§4.6); `get` only for a call
   that computes or copies.
3. Is it a value? `UPPER_CASE` with its words separated; a default is written as a number in its settings
   struct (§4.8).
4. Does a contract fix the name? Then the contract's form (below).

Template parameters follow their own rule. A type parameter -- also a
constrained one, `template <std::integral int_type>`, and a template template parameter -- is `snake_case`
and ends in `_type`, so a reader sees at once that the name stands for a type: `archive_type`,
`processable_type`, `args_type` for a pack. The name carries no further `T` or `Type` (`config_type`,
not `config_t_type`). A parameter without a specific role may stay a single
capital letter, with an `s` for a pack (`T`, `U`, `R`, `F`, `Ts`); nothing else is exempt (`Args` is
`args_type`, `URBG` is `urbg_type`). A non-type parameter is `UPPER_CASE`, as the other constants: `N`,
`N_DIM`, `CAP`, `N_POOLS`. Where the natural name is already a member alias of the template
(`using key_type = ...`), the parameter takes a more specific name (`ordered_key_type`), because the alias
is public API and stays.

```cpp
template <typename archive_type>
void serialize(archive_type &ar, unsigned int version);

template <typename T, std::size_t CAP>
class GPreallocatedMPMCQueueT;

template <typename... args_type>
void emplace_back(args_type &&...args);
```

Two points deserve emphasis. First, **local variables and function parameters are `snake_case`**, not
camel case. Second, **private and protected data members are `snake_case` with a trailing underscore**: the
body of the name is lower-case. Public data members, found in
plain settings, spec and C-ABI structs, are `snake_case` without the trailing underscore
(`probes_per_round`); renaming a member that backs a configuration key does not by itself rename the key,
which follows §4.4.

```cpp
// From GOptimizer (excerpt): a camelBack method, a snake_case parameter, a snake_case_ member.
class GOptimizer {
public:
    void setCopyBestIndividualsOnly(bool copy_best_individuals_only);
    [[nodiscard]] bool copyBestIndividualsOnly() const;
    // ...

private:
    bool copy_best_individuals_only_ = true;
    // ...
};
```

**Values and variables.** `UPPER_CASE` is for values. A mutable global, static or `thread_local` variable
(rare: §6) is `snake_case`, with a `g_` or `t_` prefix allowed but not required (`t_worker_pool`); a private
static data member is named as a private member (`update_in_place_`). Two kinds of `const` object are
variables too: an object kept only for what its constructor does at start-up (`g_ea_registrant`), and an
object changed behind a `const` pointer (`static GPolymorphicRegistry *const inst`, never destroyed on
purpose). clang-tidy cannot tell the second kind from a constant, so its declaration carries a
`NOLINT(readability-identifier-naming)` that says so.

**Namespaces** are `CamelCase` without exception: a namespace alias (`namespace OA =
Gem::Geneva::OptimizationAlgorithms`) and a namespace for implementation details (`Detail`) as well.

**Names fixed by a contract** keep the form the contract gives them, but only names a contract *requires*:
the members the standard library requires of a type (`param_type`, `result_type`, `value_type`, ...), the
members a class supplies to a Geneva concept (`class_name`, `genome_only`, `oa_mnemonic`,
`oa_algorithm_name`), the traits of an archive (`is_saving`, `is_loading`), and the `is_...` traits,
`..._v` variable templates, the free functions `to_string` and `from_string` and the `default_seed` of a
random engine. A class that merely resembles a standard or third-party class is named by the rules
(`GNormalDistributionT`, not `g_normal_distribution`); the names of a library the collection no longer
uses are no contract (weft: `Nvp`, `makeNvp`, `GAccess`); an old project or company name goes
(`CommonInterface`). A free function found by a name fixed outside C++ name lookup -- the C-ABI entry point
of a module, an archive hook or an enumeration's name table found by ADL -- carries the prefix
`gem_` and is `snake_case` (`gem_module_manifest`, `gem_archive_serialize`, `gem_enum_names`).

### 4.1 The method-name carve-out (methods containing an underscore)

`camelBack` is the rule for functions and methods, but `.clang-tidy` exempts **any method whose name contains
an underscore** (`readability-identifier-naming.MethodIgnoredRegexp: '.*_.*'`). That single carve-out
deliberately covers three legitimate `snake_case`-flavoured method families, so none of them is a lint
violation:

1. **The trailing-underscore private-virtual hooks** — Geneva's core extension pattern: `load_`, `save_`,
   `clone_`, `compare_`, `addConfigurationOptions_`, and the like.
2. **The STL container surface** — the container templates mirror `std::`: `push_back`, `pop_back`,
   `emplace_back`, `shrink_to_fit`, `max_size`, `begin`/`end`, and so on. Forcing these to `camelBack` would
   break the drop-in-replacement contract.
3. **`snake_case` internal helpers** — e.g. `compare_base`, and helpers in the newer
   transport / concurrency layers that mirror an STL/Boost.Asio idiom (`async_schedule`).

New code that is **not** one of these cases uses `camelBack`. When a name could go either way, prefer
`camelBack`.

### 4.2 The type aliases are unconstrained on purpose

The type-alias row above is deliberately unconstrained. Geneva's container templates mirror the standard
library surface (`value_type`, `const_iterator`, `size_type`, …), and forcing those into `CamelCase` would
break the contract that lets the containers be used as drop-in replacements.

### 4.3 The `G` / `T` / `I` affixes

The keyword decides the affixes. A `class` has behaviour and begins with an upper-case `G`
(`GParserBuilder`, `GOptimizer`), a class template ends with an upper-case `T` as well (`GSingletonT`,
`GGenomeT`), and an interface class, which only declares what a derived class supplies, ends with an
upper-case `I` (`GProducerDescriptionI`, `GMPIPollReceiverI`); an interface that is a class template ends
with `IT` (`GOptimizerIT`). A class has behaviour when it keeps invariants of its own or offers member
functions beyond reading and writing its members. A plain value -- settings, bounds, a result -- is a
`struct` and carries no affix, a struct template included: `Bounds`, `Unbounded`, a `GaussSettings`, a
`Fitness`. The affixes apply in tests, examples, benchmarks and documentation programs as in the libraries,
since users copy them. A name that would collide with an existing name takes a more specific one
(`GCapturedReport`, not a second `GCapturedLog`). clang-tidy checks the `G` of every `class`
(`ClassPrefix`); the `T` of a class template and the enumerator rule of §4.7 are checked by the tests
`ClassTemplatesEndInT` and `EnumeratorsNotRepeatingType`. A name fixed by a contract (above) keeps its form.

### 4.4 Stability: names are aligned before the freeze and frozen after it

Until the API is frozen, the rules of this section apply to the whole tree, public names and configuration
keys included. A name that does not follow them is renamed at every place that names it -- callers,
documentation, examples, configuration files and the configuration reference -- in one change (Invariants 11
and 20).

The freeze begins with stage 2 of the API freeze, for release 2.0. From then on the names that the lists in
`docs/api-surface/` record -- public classes and members, configuration keys and their values, command-line
options, algorithm mnemonics, the build interface -- are a contract with the users of the collection: a
renamed configuration key silently disables an existing configuration file, a renamed member breaks a
caller's build. Such a name is renamed only with the maintainer's approval, and the commit that renames it
carries the lists regenerated by the target `api-surface` (the tests `ApiSurfaceUnchanged` and
`ApiSurfaceMembersUnchanged` show the difference). `genome-this.txt` lists what a class derived from `GGenomeT` sees on `this->` and
`who-calls-what.md` groups the members by the role of the user who calls them; the count of `genome-this.txt`
may only fall (test `GenomeThisMembersCapped`).

A name that does not yet follow the rules carries the marker
`NOLINTNEXTLINE(readability-identifier-naming): frozen public name (CODING-STYLE 4.4)` (or a `NOLINTBEGIN` /
`NOLINTEND` pair around several). The test `FrozenNameMarkersCapped` counts these markers under `libs/` and
fails when there are more than the ceiling kept beside the test in `CMakeLists.txt`: a new name follows the
rules instead of carrying a marker, and a change that aligns names lowers the ceiling to the new count, down
to 0 -- or to markers each of which states why its name stays.

### 4.5 Short, telling names

A name says what the thing *is*, in the reader's terms: `best_parameters`, not `xy` or `p`, and not
`vector_of_best_parameter_values_found`. Prefer the shortest name that still tells; a reader should not have
to look up a declaration to know what a variable holds. Single letters and terse names are fine where they
mirror a formula the code implements (`dx`, `dy` for x - 1 and y + 2) or index a short loop. A name does not begin with a digit and is no single letter outside a formula or a short
loop (`temperature()`, not `t()`; `drawOption()`, not `2DOpt()`). This is a judgment rule, not a linter rule.

### 4.6 Properties: read by their name, written with `set`

A property is read by its name, without a `get`, and written by `set` and the same name:
`nProducerThreads()`, `checkpointFile()`, `numberOfResults()`, `settings()`, and so `iteration()`,
`nAlgorithms()`, `validityLevel()`; `setCopyBestIndividualsOnly()`. A bool property with a setter is read by the
setter's word (`setDrawLines()` / `drawLines()`, `setCopyBestIndividualsOnly()` /
`copyBestIndividualsOnly()`); a bool without a setter reads as a statement, as a rule `isX()` or `hasX()`:
`isValid()`, `hasMonitors()`, `isParent()`. `get` is kept for a
call that computes or copies something costly, so that the prefix tells the reader the call is more than a
read: `getBestGlobalIndividual()` returns a copy of the best individual of the run.

### 4.7 Enumerations

An enumeration type is `CamelCase`, as every type: `ScanMode`, `SlotFill`, and so `SortingMode`,
`MaxMode`, `StepControl`. The enumeration of an algorithm's setting lives in
`Gem::Geneva::OptimizationAlgorithms`, beside the algorithm, so that the settings of one algorithm are all
named from one namespace. The enumerator rule is for scoped enums (`enum class`); an unscoped enum is rare and needs a reason. An
enumerator is `UPPER_CASE` with its words separated by underscores, and does not
repeat its type's name, which stands beside it anyway -- in code as the type (`ScanMode::AROUND_START`), in a
configuration file as the key:

```cpp
// Not this:  sortingMode::MUPLUSNU_SINGLEEVAL, duplicationScheme::RANDOMDUPLICATIONSCHEME
// but this:  SortingMode::MU_PLUS_NU_SINGLE,   DuplicationScheme::RANDOM
```

An enumerator that a configuration file names is a configuration value: the file spells it exactly as
its C++ name (one name table, no mapping of case or spelling between the two; this holds for a name table whose file is
no configuration file as well, record and plot files included -- only a string another program fixes keeps
that program's spelling, as ROOT's draw options of `DrawOption2D`), and it is renamed
together with the configuration reference (§4.4). Where enumerators of one type differ by a property,
each of them names it, so that none reads as the general case: the sorting modes of the EA say on
both sides whether they rank by one evaluation criterion or by Pareto dominance
(`SortingMode::MU_COMMA_NU_SINGLE` beside `SortingMode::MU_COMMA_NU_PARETO`, where `SINGLE` means one
evaluation criterion).

### 4.8 Defaults and named constants

The default of a setting is written as a number (a string as its text) in the initializer of its member in
the settings struct,
which is the one place the configuration file is written from:

```cpp
// Not this:  constexpr std::uint32_t DEFAULTMAXIT = 1000; ... std::uint32_t max_iterations = DEFAULTMAXIT;
// but this:
std::uint32_t max_iterations = 1000; ///< The maximum number of iterations (0: none)
```

A named constant with a single use is written at that use instead. A constant used in several places is an
`inline constexpr` variable (§6), a string one a `std::string_view` (never a `std::string` at namespace
scope, which is one object per translation unit, built at start-up), and its name separates its words:
`DEFAULT_SIGMA_SIGMA`, not `DEFAULTSIGMASIGMA`. A constant carries no library letter
(`CONSUMER_DEFAULT_PORT`, not `GCONSUMERDEFAULTPORT`; the namespace names the library) but keeps a prefix that
names its class or file (`GEEI_...`); a constant without a use is removed. Where one default sets several
members and means one fact, it is written once and the other place reads the struct's default
(`GParameterScanSettings{}.population_size`). A name that a user's program or script names (an environment
variable) stays a public `std::string_view` constant even with one use.

### 4.9 "No limit": 0 or not set

A setting that limits a quantity takes 0 for "no limit" where 0 is no sensible limit: `max_iterations`,
`max_evaluations`, `max_duration`. Where 0 is a value the setting can really have, "none" is "not set": the
member is a `std::optional`, null in the configuration file, as `quality_threshold`, for which a fitness of 0
is a real threshold. The comment of every such member says which of the two applies, right after what the
member is: "The maximum number of iterations (0: none)", "A raw fitness at or beyond which the run stops
... (not set: none)".

## 5. Layout and control flow

Layout is owned entirely by `.clang-format`: rather than memorise it, run the formatter. The rules below are
recorded so the intent is on file and hand-written code starts close to target.

Indentation is four spaces; tabs are never used. Lines stay within a hundred columns. The opening brace of a
function, class, `struct`, `enum` or `namespace` sits on the same line as its header, and so does the brace
that follows a control statement. Namespace bodies are **not** indented, and access specifiers are dedented to
the enclosing scope. There is no space between a control keyword and its parenthesis (`if(condition)`, not
`if (condition)`).

```cpp
if(condition) {
    // ...
}
else if(other_condition) {
    // ...
}
else {
    // ...
}

for(auto it = v.begin(); it != v.end(); ++it) {
    // prefer the pre-increment ++it, which matters for iterators
}

try {
    // code that may throw
}
catch(const Gem::Common::gem_exception &e) {
    // handle it; catch by const reference
}

do {
    // ...
}
while(condition);
```

A `switch` indents its `case` labels to the `switch`, gives each case a `break`, and wraps any case that needs
its own local variables in a block:

```cpp
switch(mode) {
case ScanMode::RANDOM:
    // ...
    break;

case ScanMode::GRID: {
    std::string buffer; // a case-local variable needs its own block
    // ...
} break;

default:
    // ...
    break;
}
```

Constructor-initializer lists and inheritance lists are broken one entry per line, with the colon and the
separating commas leading each line. The opening brace follows the final entry. A `template` declaration goes
on its own line, and pointers and references bind to the right (`T *p`, `T &r`).

```cpp
class GDerived
  : public GBase
  , private GHelper {
public:
    GDerived();
};

GDerived::GDerived()
  : GBase()
  , value_one_(1)
  , value_two_(2) {
    // body
}

template <typename T>
bool isAcceptable(const T &candidate) {
    return candidate.valid();
}
```

A too-long **argument list** also wraps one argument per line with the closing parenthesis on its own line —
but with **trailing** commas, not comma-first: clang-format cannot emit leading commas for parameters (it does
for constructor-initializer and inheritance lists, above, but not for parameter lists), so the trailing-comma
form is the formatter's output and is authoritative here:

```cpp
void myComplicatedFunction(
    const double &argument_one,
    const double &argument_two,
    double &write_to_me
) {
    // ...
}
```

Every parameter of a function with a body is named, and a declaration in a header uses the same name as the
definition (`readability-inconsistent-declaration-parameter-name`, strict, checks that they agree). The source
of a copy or move constructor or assignment is called `cp`. Defaulted and deleted special members keep their
parameters unnamed, since they have no body. For a setter of a private member, the parameter name mirrors the
member (without the trailing underscore), and the function name mirrors it too.

Namespaces close with a naming comment — `} /* namespace Gem::Common */`. clang-format **preserves** this form
but never generates it (`FixNamespaceComments: false`), so it is author-maintained; write it by hand and do
not let a tool rewrite it to `} // namespace ...`.

### 5.1 Where clang-format cannot express the convention

A few layout intentions cannot be produced by clang-format; they are the author's (and reviewer's)
responsibility, and this document — not an imagined formatter output — is their statement of record. These are
**limitations, not contradictions**: the configuration realizes everything it can, and `.clang-format`'s own
comments note the same gaps.

- **Leading commas apply to constructor-initializer and inheritance lists, but not to parameter lists.**
  clang-format emits comma-first for the former and trailing-comma for the latter (§5); there is no setting
  that makes parameter lists comma-first.
- **The class opening brace is always attached**, for a derived class as for a plain one: a brace line of
  its own for a derived class only cannot be made conditional, so all class heads read `… {` on their final
  line.
- **The namespace-closing comment** (`} /* namespace X */`) is written and maintained by hand (above).

The remaining human-only conventions (Doxygen completeness, the license banner, header parameter-name
omission, `typename` over `class`, the `G`/`T`/`I` affixes, one-class-per-file) are listed in §8.

## 6. Modern C++ usage

The code targets **C++23** throughout (the active standard is set centrally by `CMAKE_CXX_STANDARD` in
`CMakeModules/CommonGemBuild.cmake`, driven by `genevaConfig.gcfg`; write to whatever standard that names —
Inv 16). The rules below are mostly enforced by the `modernize`, `cppcoreguidelines` and `google` check
families.

- **Sized integers from the standard library.** Use `std::uint32_t` and friends from `<cstdint>`, not
  `boost::uint32_t`: explicit, portable widths instead of a bare `int`.
- **`noexcept`, never `throw()`.** Exception specifications use `noexcept`; the dynamic `throw()` form is
  not used.
- **No `using namespace` at file or namespace scope of a header**: there it would reach into every file that
  includes the header. Inside a function body, and at file scope of a source file, it is acceptable.
  `using namespace std;` is not used; `std::vector` is written with its scope. The check
  `google-build-using-namespace` is switched off, because it would also flag the allowed uses, so the rule is
  kept in review.
- **No `#define` for constants, and no function-like macros.** A named constant is an `inline constexpr`
  variable, which is typed and obeys scope; a would-be function macro is a template or an `inline` function.
  The handful of macros that genuinely must remain (visibility and build-guard macros, and a few that capture
  `__FILE__`/`__LINE__` at a throw site) are listed explicitly in `.clang-tidy`.
- **A check is one call of one of the two helpers of `common/GChecks.hpp`**, so a reader sees at once
  that it is a check and not program logic. A cheap precondition or invariant (a comparison, a size, a null
  test) is `Gem::Common::checkThat(condition, "what went wrong ", value)` and is on in every build; a check
  whose cost would count in a release build (a loop over all elements, a `dynamic_cast` or a test on a path
  run for every random number) is `GEM_DEBUG_CHECK(condition, ...)` and is on only without `NDEBUG`. Both
  throw `gem_exception` with the place of the check. A check is not open-coded as `if(...) throw`, and no
  project macro switches code on by build type.
- **No C-style casts.** Use `static_cast` and the other named C++ casts, so the kind of conversion is explicit
  and searchable.
- **Smart pointers are made with `std::make_shared` and `std::make_unique`**, not from a naked `new`
  (`std::shared_ptr<T> p(new T(...))`, `p.reset(new T(...))`): the shared case needs one allocation
  instead of two, the object is owned from the moment it exists, and a review finds no `new` to check (Inv 21).
  `new` stays only where a make function cannot do the job -- a constructor that is private and reached
  through a friend, a `unique_ptr` with a deleter of its own -- and then the site says why, in a comment
  above a `NOLINTNEXTLINE` for `modernize-make-shared` / `modernize-make-unique`, the two checks that
  keep the pattern out.
- **Prefer the modern spelling.** `override` on overriding functions, `nullptr` for null pointers,
  `emplace_back` over `push_back` of a temporary, range-based `for` where it reads more clearly, and `auto`
  where it removes a long, redundant type name — all nudged by the `modernize` checks.

```cpp
// Not this:
//   #define DEFAULT_POPULATION_SIZE 100
// but this:
inline constexpr std::size_t DEFAULT_POPULATION_SIZE = 100;

// Not this:
//   std::shared_ptr<GHistogram1D> histogram(new GHistogram1D(100, 0., 1.));
// but this:
auto histogram = std::make_shared<GHistogram1D>(100, 0., 1.);
```

Two long-standing rules carry over unchanged. **const-correctness** is taken seriously: anything that can be
`const` should be, from member functions that do not mutate their object to parameters passed by reference.
And **non-const global variables are avoided** — Geneva is heavily multi-threaded, and mutable global state
is a race waiting to happen. Where one is needed (a mutex that guards a process-wide resource, for example), it is
named as section 4 says.

## 7. Concurrency

Because so much of Geneva runs in parallel, a few rules exist not for tidiness but for correctness, and the
`concurrency` check family watches for the common mistakes. The most useful habit: a function that may be
called from several threads and that takes or returns data should prefer to pass it **by value** rather than
by reference, so no two threads end up sharing — and racing on — the same object. Shared mutable state is
confined to a few well-audited, explicitly-guarded places; everywhere else, immutability and value semantics
are the first line of defence. (This is the code-level companion of DEVELOPMENT-INVARIANTS Inv 2 — concurrency
primitives come only from `common/concurrency/` — and Inv 21 — resources are owned by RAII.)

## 8. What the tools do not check

A handful of conventions cannot be expressed as a `clang-tidy` check, or only partially, and so remain the
responsibility of the author and the reviewer (they are also noted at the foot of `.clang-tidy`):

- the presence and completeness of Doxygen comments on every file, class, function and member;
- the exact license banner at the top of each file;
- no `using namespace` at file or namespace scope of a header (its check would also flag the uses that are allowed);
- the preference for `typename` over `class` in template parameter lists;
- whether a type is a `class` or a `struct` (§4.3), a judgment; once it is a `class`, clang-tidy checks the
  `G`, and two tests check the `T` of class templates and the enumerators of §4.7;
- the rules of §4.6, §4.8 and §4.9 for properties and defaults (clang-tidy checks only the case of a
  name);
- the file-naming and one-class-per-file rules, which live at the filesystem level;
- the freeze of public names and configuration keys (§4.4), which the lists in `docs/api-surface/` and
  their tests guard rather than a lint rule.

None of these is onerous, and all of them repay the small effort: together with the machine-checked rules,
they are what lets a newcomer read any file in the collection and find it already familiar.
