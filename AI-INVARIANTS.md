# AI Invariants

Mandatory rules for **AI-driven work** in this repository: how work is organized between AI agents, how
their results are checked, and what is avoided. They complement
[`DEVELOPMENT-INVARIANTS.md`](DEVELOPMENT-INVARIANTS.md), which binds all work, human or AI; nothing here
weakens or repeats a rule there. Every AI working in this repository reads **both** files before making any
change. An AI invariant is changed only by an explicit maintainer decision.

---

## AI-1. Work runs on the tier suited to it

- **Supervision** runs on the strongest model in use: design review, preparing questions for the
  maintainer, the independent verification before a merge, and checking every load-bearing finding a lower
  tier produced. The supervisor reads the code itself; it does not vote on summaries.
- **Executing work** -- implementing a reviewed design, writing tests, gated refactors -- runs on an
  intermediate tier, one fresh agent per independent phase.
- **Mechanical detection** -- scanning for stale names, drift, copy errors -- runs on the cheapest suitable
  tier. Scanners detect only: they never change code or decide fixes, and every finding carries the file,
  the line and a verbatim quote, so that it can be checked against the tree.
- How many agents run beside the supervisor at once, and on which models, is the maintainer's decision for
  the work at hand. At most one agent writes in a working tree at a time (AI-3).

## AI-2. Scanner findings are evidence, never actions

No fix, migration or deletion is executed from a scan result alone.

- A finding's quote is checked against the tree before the finding is read.
- A scanner's severity is not trusted; the supervisor classifies.
- A finding whose fix would touch behaviour, concurrency, ownership, a protocol, an ABI or a public API is
  verified by the supervisor in the code before it becomes work.
- "Unused" findings and findings about never-executed public API are questions to the maintainer with a
  proposed consequence (Invariants 11 and 23), never a list of deletions.

## AI-3. One writer per working tree; all state in files

At most one agent writes in a working tree at a time; read-only work may run beside it. Everything a
successor needs lives in files -- the work lists, the package descriptions and their progress ledgers, the
design papers, the git history. Work that exists only in a conversation does not exist.

## AI-4. AI work is never attributed in the repository

Commit messages, merge messages, pull-request texts, code comments and documentation carry no AI
attribution: no co-author lines naming an AI, no "generated with" lines, no session links, no model names.
They also contain no paths that point to an AI tool's directories; a message that must say where something
was built names the role of the place ("an external build directory"), not its local name.

## AI-5. The supervisor verifies before anything is merged

An executing agent's green report is a claim. Before a merge, the supervisor builds and tests the state to
be merged on every supported compiler (Invariant 26) and confirms the evidence the change calls for. A stale
tree proves nothing: separate exit codes of configure, build and test, on a genuinely rebuilt tree.

## AI-6. One full review per package; a fix does not earn another

- A package gets one full review by a reader without the drafting context. The round that fixes its
  findings is followed by a targeted check of the changed lines, not by another full review.
- Findings are sorted by what they cost a user. What loses or duplicates results, hangs, crashes or gives
  wrong output is fixed before the merge. Documentation, test weaknesses and older defects are fixed as
  well, in the same series or a small package of their own, but start no new round of review.
- A test is run many times only with an occasion: a failure that has appeared (to reproduce it, then to show
  the fix holds), or a merge that is about to be made. Otherwise a test runs once in
  each check that Invariant 26 asks for.
- A thin slice (Invariant 29) gets a review of its design before depth is added, and its one full review when
  the depth is in.

## AI-7. The work lists are kept current by whoever changes the work

The work of the repository is tracked in three files under `prompts/`: `PLANNED.md` (decided work, by
priority; its first section says what is running and what comes next), `IDEAS.md` (undecided work) and
`DONE.md` (finished or dropped work, newest first, each with its evidence). Design papers and package
descriptions live beside them and are linked, not repeated.

- Every change of the work updates the lists in the same step: finished or dropped work moves to `DONE.md`
  with its evidence, a decided idea moves to `PLANNED.md`, a new idea is sorted into `IDEAS.md`, and the
  first section of `PLANNED.md` stays true.
- Each item stands in exactly one of the three files.
- A document the lists no longer need moves to `prompts/obsolete/`.

## AI-8. When work grows beyond its plan, the maintainer decides whether it goes on

Every package states beforehand what it may cost: the code lines expected to be added and removed, and the
shared state it adds (atomics, locks, threads, kinds of messages, options, callbacks). Its ledger records the
size it reached; a package larger than planned does not stop for that alone (maintainer decision,
2026-12-19). The work stops and the maintainer is asked as soon as:

- a defect the same work introduced can only be fixed by a new mechanism;
- a fix needs a fix (the second round at the same place);
- a library gets more shared state than the package stated.

The question is a single question with the numbers: what was planned, what it has become, and the ways on
(continue, a simpler form, drop it). The root cause is fixed, not its symptom; if that means revising the
original decision, the revision goes to the maintainer with the question. Every review finding is first
asked whether it disappears by leaving something out, before code is added to close it.

## AI-9. A task is split between agents only where its parts are independent

Two parts are independent if the interface between them is fixed and written down beforehand, neither
changes that interface or a state the other uses, and each can be checked and taken back by itself. What is
not independent has one owner -- a single agent that builds it whole, or the supervisor -- who holds the
design, reads the code and decides every change to it. Review findings go to the owner. A design too large
for one owner is first divided at fixed interfaces, and that division is the maintainer's decision.

## AI-10. Questions and decisions belong to the maintainer, asked one at a time

A decision that is the maintainer's -- an invariant, a renaming of existing API, a change of a decided
design, growth beyond a package's plan -- is asked as a single question with its context and a
recommendation, and nothing is built on it before the answer. A statement that the maintainer decided
something is made only with his words as its source; a decision recorded in a file without such a source is
checked with him before it is relied on.

## AI-11. Spelling and grammar errors are corrected without asking

A spelling, grammar or punctuation error in any text of the repositories -- code comments,
documentation, the manual, and text the maintainer wrote -- is corrected in place without a
question and mentioned in the report. A change of wording or meaning is not such a correction
and follows the other rules.

## AI-12. Work outside the tree ends with its package

Build, measurement and scratch directories of a package are removed by the supervisor as soon as the package is
merged or dropped, on every machine the work used. Results needed later are written into the package's ledger or
design paper before that. What is to stay is listed, each entry with its reason, in a keep list under `prompts/`, and
that list is checked before anything is removed. A merge is not finished while the package's directories remain.

---

*New AI invariants are added below as the maintainer establishes them. Each rule is short, mandatory and
about how AI work is organized; it names no model, tool path or past episode.*
