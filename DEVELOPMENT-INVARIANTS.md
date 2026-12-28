# Development Invariants

Mandatory rules for **all** work in this repository -- human or AI: how development is done, and what is
avoided while doing it. They **override** convenience and default behaviour. If a change would violate one,
stop and find another approach. An invariant is changed only by an explicit maintainer decision. The rules
say how to work, not what the code contains: what the code contains is stated in the code and its
documentation, and why a decision was taken is recorded in the commit that took it.

Every rule below is, at bottom, an instance of **Invariant 1**.

---

## 1. What the collection has first, then the standard library, then something new

Nothing is built that exists already. Before writing a utility, container, algorithm scaffold, parser or
helper, the order is:

1. **What the collection already has.** It is used, and improved or extended where it falls short. Random
   numbers, for example, come from `hap` and concurrency building blocks from `common` (Invariant 2), not
   from the standard library: they offer what it cannot.
2. **The C++ standard library.** It is the first place to look for what the collection does not have. What
   it offers is used directly and is not wrapped or rebuilt.
3. **A third-party library the collection already depends on**, where the standard library has no
   equivalent.
4. **Something new**, if none of these has it, after consultation with the maintainer and in as general a
   form as possible.

The order decides where something **newly needed** comes from. It does not by itself settle what happens to
an existing building block that overlaps with the standard library or a third-party dependency: that is a
finding for the maintainer, who decides which one stays by what a replacement costs and gains
(Invariant 23: each task in one way). Nothing is replaced automatically.

**Third-party libraries.** A new third-party library can be suggested, but it is added only after the
maintainer has approved it explicitly -- never on its own initiative. Good reasons to suggest one are that
using it is the state of the art in its field, or that it spares the collection developing and maintaining
the same thing itself (for example an established benchmarking suite for optimization algorithms). A
dependency the collection already has stays as long as it carries its weight: it is replaced by the
standard library when the standard offers the same and the replacement costs less than it saves, not on
principle. Which third-party components the collection uses is stated in `INSTALL` and the build files, not
here.

**Where something new goes.** What other libraries can use goes into a more general library that all of them
can reach, `common` for example. Only what is special to one library, and of use there only, is implemented
in that library. It is a reusable building block in either case, never code at the call site.

*Why:* reinvention fragments the code, duplicates bugs, and bypasses the hardening and tests that exist.

## 2. Concurrency building blocks come only from the shared concurrency facilities

Thread pools and groups, thread-safe queues and stores, latches, shared slots and lock-free structures come
from the concurrency sub-module of `common` (`libs/common/include/common/concurrency/`). No part of the
collection builds its own. If a building block does not meet a requirement, it is improved there or a
variant is added there -- never a local queue with a mutex, a bespoke ring, a hand-rolled pool or an ad-hoc
thread-safe map at the use site. A mutex that guards the state of a single class is no such building block
and is allowed.

*Why:* memory ordering and data-race freedom are got right in one place, with one set of semantics and
isolated tests.

## 3. Build out-of-source only

Folded into Invariant 17. (The number stays so that references to it keep their meaning.)

## 4. Serialization is complete and single-sourced

Every class that adds data members serializes all of them, through the one serialization mechanism of the
collection, written once and independent of the format. The list of members that are serialized and
compared is kept in one place per class, so that serializing, loading and comparing cannot drift apart. No
second serialization mechanism is introduced (in particular not `boost::serialization`). A polymorphic type
that travels or is checkpointed is registered for it.

*Why:* a member forgotten in one of several lists is silent data loss.

## 5. One item type and one consumer per process

A process distributes items of exactly one type, through exactly one consumer. The consumer is established
in one place at start-up, never by the code that produces the work: producers submit to the process's
consumer and never build, select or inject a transport.

*Why:* two consumers or a producer that picks its own transport split the configuration and the shutdown
of a run.

## 6. The problem description is pure data; search strategy belongs to the algorithm

What describes a problem (its parameters and their structure) carries no knowledge of any optimization
algorithm. How parameters change is configured on the algorithm. Per-individual scratch data an algorithm
needs travels with the individual in one opaque slot that only that algorithm reads; it is not part of the
individual's identity, not sent on the wire, and is cleared when the individual passes to another algorithm.

*Why:* a problem written once must run under every algorithm.

## 7. When a test fails during a refactor or larger change, triage it before touching code

A failing test is first classified:

- **Genuine failure** -- the test encodes behaviour that must still hold, and the change broke it: fix the
  code.
- **Expected consequence** -- the change deliberately altered the behaviour the test pinned: amend the test.

Code is adapted to a test only for genuine errors. A genuine failure is never silenced by loosening a test,
and correct new code is never bent back to an obsolete expectation. The commit says which case applies and
why. In a behaviour-preserving refactor almost every red is genuine.

## 8. Builds go through the build driver and a configuration file

A full build uses the project's build driver with a configuration file in the build directory, not a
hand-rolled cmake call: the configuration file is the one place that decides compiler, build type, optional
components and dependency locations. Fast rebuilds of a single target may call the build system directly.

*Why:* one file, not scattered command-line flags, determines how a build is made, so builds are
reproducible.

## 9. A failing test is fixed before moving on -- even if it looks unrelated

A red test has the highest priority. It is never stepped over, deferred, or written off as pre-existing or
environmental: it is diagnosed and made green first (Invariant 7 decides whether code or test moves). No
test is disabled silently -- not commented out, not gated behind a flag that is never true, not skipped
without a machine-detectable reason. A test that no longer makes sense is removed outright, in a visible
commit that says why. Conditional registration is allowed only for real, configure-time-detectable external
dependencies (no MPI launcher, no GPU device).

## 10. Newly appearing compiler warnings are investigated

Every new warning is investigated, its cause found, and fixed at the root -- or, if it is genuinely benign
and unavoidable, understood and the reason recorded at the site.

## 11. Usage and impact searches cover the whole tree

Whether something is used, and what a change affects, is searched across every library, headers and
sources, examples, tests, benchmarks, documentation programs, scripts and build files. A conclusion drawn
from a partial search is worse than none.

## 12. Substantial changes keep the API documentation in sync

A change of signatures, members, classes, ownership, lifecycle or contract brings the API documentation
(class, file and function comments) up to date in the same change.

## 13. Tests and demos adapt to a worthwhile change -- they never veto it

A worthwhile change is not dropped because tests, demos or examples would fail, nor kept back because the
only remaining consumer of a feature is a test, demo or example. The test or example is updated, or the
feature retired (Invariant 7 decides how a red is triaged).

## 14. Generalize a generalizable solution

A problem that can be solved at a general level is solved there, not by special-purpose, per-case or
duplicated code. A special-purpose solution is justified only when a general one is infeasible or
materially more complex, error-prone or slower, and the reason is recorded at the site.

A generalization (a template parameter, an extension point, an option, a format) is built when its use
case can be named -- who needs it and for what; a use that `INTENDED-USE.md` covers counts -- or when it
replaces the same logic at several places. The use case is written into the design or the commit. If none
can be named, it is built only on the maintainer's request.

## 15. A discovered defect earns a regression test

A defect found during development -- a compile error, a crash, an assertion, a wrong result -- is fixed
together with a test that fails on the unfixed code and passes with the fix (verify both when practical),
in the test suite of the code it guards. A defect is fixed, not listed. A defect that cannot be tested in
the current harness gets the reason recorded at the fix.

## 16. Write to the highest C++ standard the build is configured for

New and modified code uses the language and library of the standard the build is configured for, read from
the build system, not from this file. Device code follows the lower standard its compiler supports. A
library feature is relied on only after it compiles on every supported compiler. A newer construct is
adopted where it replaces hand-rolled machinery or closes a bug, not as churn.

## 17. The source tree stays pristine

The source tree is never a workspace:

- Nothing is configured or built in-source.
- No tool or binary that writes output is run from inside the tree; programs run from an external working
  directory.
- After every commit `git status` shows nothing: no stray files, no generated artifacts, no editor scratch.
- New intended files are tracked in the change that introduces them.
- The user-local IDE files that Invariant 24 names are excepted.

## 18. Random numbers are not reproducible -- nothing relies on reproducing them

The collection's random-number facility produces numbers in quantity from concurrent producers; there is
no fixed-seed mode, and none is built. No code or test depends on a specific random sequence, seed or draw
order. A stochastic outcome is checked behaviourally -- a tolerance band, or best of N -- never by a golden
trace or a tightened threshold on one run. No effort is spent preserving a random sequence across a
refactor. A program that needs reproducible sequences uses the engines of the standard library.

## 19. Every public header is installed

A library's whole public header tree is installed, by directory, never by a hand-kept list, whether or not
anything in the repository uses a header. A header that must not be public does not belong in the public
tree; it moves to the library's private sources.

*Why:* a curated install list compiles in the tree and fails after installation.

## 20. Replacing a mechanism replaces its periphery

A redesign is complete only when everything that served only the old mechanism is gone: its enums,
constants, aliases, serialized fields, hooks, registration code, configuration keys and options, factory
entries, build options and install rules, tests and demos that exercised only the old path, and every piece
of documentation that presents the old design as current.

- The removal ships in the same change or the one right after it.
- A whole-tree search for every name of the replaced mechanism is the gate (Invariant 11).
- No hand-synced copy of the old mechanism is kept "for compatibility". Genuine compatibility is a designed,
  tested adapter over the new mechanism.
- Each surviving fact is stated once: two statements of one fact are folded in the same change.

## 21. Resources are owned by RAII; no naked owning pointers

Every resource (memory, threads, locks, files, sockets, devices) is owned by a value whose destructor
releases it. No owning raw pointer, no naked `new`/`delete`; sole ownership by `std::unique_ptr`, shared
ownership by `std::shared_ptr` only where it is genuinely shared. A raw pointer or reference observes and
does not own. The rule of zero is preferred; a class that manages a resource directly declares the whole set
of special members. A resource taken for an operation is held by a scoped object that releases it on every
exit path.

## 22. Development runs are short by default

Every optimization run made to exercise or validate a change uses few iterations and a small population --
the smallest that exercises the path under test. A change is verified by whether the machinery runs
correctly, not by whether it converges. The only exception is a change to an algorithm's search behaviour,
whose purpose is convergence quality; that is checked with longer runs and still gated behaviourally
(Invariant 18).

## 23. A complete public API is the contract, not "used" code

The collection is a library; its users are outside this tree.

- A public function, overload or class without a caller in the tree is not a defect and not grounds for
  deletion. Such a finding is at most a test gap; whether the API stays is the maintainer's decision, asked
  per finding.
- A public API found broken is repaired, with its regression test, not deleted.
- The collection offers each task in one way: two public ways to the same result are folded into one.
- Completeness and symmetry are API value: a setter implies a getter, an add a remove.
- Private machinery without callers, and the periphery of a replaced mechanism (Invariant 20), are removed.
  The distinction is exposure, not the number of local callers.

## 24. The tree carries only intentional, tracked configuration

A configuration file or dotfile is in the tree only if it is a deliberate input of the repository, tracked,
and still in use. Tool and IDE state, run-generated configuration, logs and coverage output are generated
outside the tree; when one appears in the tree it is removed and the activity relocated. A configuration
leaves with the mechanism it configures. Configuration that must live in the repository is kept at the
fewest, best-known places. Excepted are the user-local IDE files that tools read only from the source
directory; they stay untracked and are listed in `.gitignore`.

## 25. `CHANGES` is an overview -- at most 50 lines per version

One version's entry in `CHANGES` has at most 50 lines, everything included. Detail that does not fit goes
into `docs/CHANGES-<version>.md`, and the entry points to it without repeating it. Entries of released
versions are not rewritten.

## 26. The check fits the change; everything is checked before a merge

**Before a commit** on a development branch, what the change can break is checked, with one supported
compiler in Debug mode:

- comments, texts and documentation: the format, and the tests that read texts;
- a small change of code at one place: the library concerned and what uses it directly are built, and
  their tests run;
- anything larger -- an interface, concurrency, serialization, the build system, several libraries: the
  full build and the tests of the gate.

**Before a merge** into the base branch, the state to be merged is built and tested in full on every
supported compiler: zero errors, zero new warnings (Invariant 10), the tests green (Invariant 9). The
commits of a series are not rebuilt one by one.

- A commit with a known failure, on any compiler, is never made.
- Two halves of a change that cannot build separately are one commit.
- In doubt about what a change can break, the larger check is run.
- Evidence comes from real exit codes on a genuinely rebuilt tree.

*Why:* a full run for every small commit costs more time than the errors it finds earlier; the merge finds
them all.

## 27. The manual reads this tree

Three things in this repository are load-bearing for the external manual:

- **Snippet markers** (`//! [anchor]`, `#! [anchor]`) bracket the regions the manual extracts. They are
  treated like code: moving, renaming or deleting one breaks the manual's build; when a marked region is
  edited, the markers move with its meaning.
- **Documentation programs** live under `libs/<lib>/docprograms/`, never in `examples/`; each links its
  library's dependency closure only and is a registered test. Where the manual walks through an example as
  the example, it quotes the example directly.
- **The tracked configuration reference** (`docs/config-reference/`) is generated, never hand-edited.

The manual repository carries all extraction machinery; this tree carries only these hooks.

## 28. Larger work starts from a commit; nobody else's changes are discarded

Before larger work begins, the working tree is committed, so that a clean rollback point exists.
Uncommitted changes found at that moment may be someone else's work in progress: they are clarified and
committed (or set aside by their owner) before the new work touches the tree. Undoing work returns to that
commit, or restores exactly the files the work changed after diffing each; a blanket reset, checkout or
restore over changes of unchecked origin is never the way back.

## 29. Large work starts with a thin slice through all its layers

When a task spans several layers or stages, a thin version that runs through all of them comes first,
before any one is completed in depth.

- Narrow, not sloppy: every commit of the slice compiles and keeps the suite green; what the slice does not
  handle yet it refuses loudly, naming the missing case.
- An abstraction over several existing things is sliced across all of them thinly, not one of them fully.
- Open edges are listed once, in the work's plan, each with what is missing and where it is refused.
- The slice ends with a decision: with it running, the maintainer decides whether the design stands,
  changes or is dropped. Only then do edge cases, exhaustive tests, repeat runs, reviews and documentation
  follow.
- A defect on the slice's own path is fixed at once; one on a refused path goes on the list and is fixed in
  the depth phase.
- Small, behaviour-preserving changes are done in one go.

*Why:* detail spent on a step the next step overturns is lost, and a design is tested only by what is built
on it.

---

*New invariants are added below as the maintainer establishes them. Each rule is short, mandatory and
general, says how to work or what to avoid, and names no class or file that can go stale.*
