# A declaration store for concurrent agents (proposal)

**Status: proposal. Nothing here is implemented, and nothing should be until the
owner has decided on it.** The owner has kept it as an early proposal; the
storage choice in particular is open (SQLite is not settled). It is a short design for the step proposed after C5
in [ROADMAP.md](../ROADMAP.md).

## The problem

Every agent swarm on this project has needed a git worktree per agent, a reset
of each worktree to the right base, and file-level merges at the end that
conflicted in shared files even when the agents had touched different
declarations. Bone already has what is needed to avoid that for Bone code:
declarations have an identity and a fingerprint (spec, "Declaration identity"
and "Targets and fingerprints"); `bone patch` replaces, adds and removes
declarations by identity, rejecting stale fingerprints, packages that do not
check and newly broken contracts; `bone merge` merges three ways by identity
and reports conflicts in program terms; `bone contracts <target>` and `bone
show` read one declaration and what it depends on without reading files.

What is missing is a place where many agents can hold their own version of a
package at once, cheaply, without copying the files. This note proposes a
local store of declarations with branches as overlays. Another new language
(Ship) keeps source in a SQLite database for the same reason.

Scope, stated plainly: the store holds Bone packages. The swarms that motivated
it edited this compiler's C sources and the Typst specification; the store would
not have removed their worktrees. It is for agents working on Bone code: the
packages of the C5 experiments, `examples/`, and Bone programs generally.

## The store

One store per root package, in `<package>/.bone/store.sqlite` (ignored by git).
It holds a *trunk*, a sequence of immutable snapshots numbered 1, 2, 3…, and
any number of branches.

Rows, each kept so that rendering the rows back to files gives the
canonical text byte for byte:

| Table | Key | Contents |
| --- | --- | --- |
| `declaration` | identity, versions | kind, module, name, `@stable` token, file path, order key, *leading* text, *text*, fingerprint, contract fingerprint |
| `file` | path, versions | *header* (the `module` line, the `use` lines and the comments and blank lines before the first declaration's leading text) and *trailer* (everything after the last declaration) |
| `opaque` | path, versions | the package manifest `bone.package`, whole |
| `snapshot` | version | parent version, the branch it landed, time |
| `branch` | name | base version, head counter |
| `overlay`, `overlay_file`, `overlay_opaque` | branch, key | an operation (`replace`, `add`, `remove`) and the full row it puts in place |

- *Identity* is the key `bone merge` matches by: the semantic identity,
  derived from the `@stable` token when there is one, else from kind, module
  and name.
- *Text* is the declaration's canonical text with its attached `///` comments,
  as the declaration index already extracts it (`compiler/declarations.bone`);
  the *fingerprint* is the existing `fp:` of that text.
- The *contract fingerprint* is new: the SHA-256 of the declaration as `bone
  contracts` prints it, bodies removed. Two versions with the same contract
  fingerprint promise callers the same thing, so it says cheaply whether a
  change can affect dependents.
- *Leading* text is what lies between the previous declaration and this one's
  doc comments: blank lines and free comments. This is the rule `bone merge`
  already uses: a comment outside declarations belongs to the declaration
  below it, or to the file header or trailer.
- The *order key* is a text key that sorts between its neighbors in the file,
  so inserting a declaration never rewrites other rows.

A file is then exactly its header, followed by each of its declarations in
order-key order as leading text plus text, followed by its trailer. Import formats
first (`bone fmt`), so export of an import equals the formatted files. Where
the formatter declines a file and the index keeps the author's text, the same
concatenation still reproduces that text, since the pieces are spans of it. A
round-trip test over `examples/` and the program corpus pins this property; no
run-time validator is added.

Only trunk rows are versioned: each has `from` and `to` versions, so trunk at
version *v* is the rows with `from ≤ v < to`. A landed snapshot changes only the
rows it touches.

## Branches as overlays

A branch is a base version of trunk plus an overlay: a set of replaced, added
and removed rows. Creating one writes one `branch` row; nothing is copied.
Reading a branch is trunk at its base, with the overlay applied. Branches are
made from trunk only; branches of branches are not in this proposal.

**Commit** to a branch is a checked patch with exactly the rules of `bone
patch`: every base fingerprint must match the branch as it is; the result is
formatted, the whole package is checked as `bone check` checks it, and the
contract and behavior runs of `bone patch` reject a newly broken contract
unless `--accept-broken` is given. Only then are the overlay rows written. The
report is that of `bone patch`.

**Landing** a branch is `bone merge` with base = trunk at the branch's base
version, ours = trunk at its head, theirs = the branch. Conflicts are
reported in program terms, as `bone merge` reports them, including the semantic
conflict when the merged package does not check. The land also runs the
contract and behavior check of `bone diff` on the merged result against trunk
head (the "tool parity" item of the roadmap) and rejects a newly broken
contract, like a patch. The land report also lists declarations of the branch
whose dependencies changed their contract fingerprint on trunk since the
branch's base: a case that checks and may still be wrong. A clean land writes
one new trunk snapshot and deletes the branch, or with `--keep` rebases it.

**Rebase** moves a branch's base to trunk head by the same merge, keeping the
result as the new overlay. An agent rebases to pick up work others have landed;
until it does, its view does not change.

## Concurrency

Agents are separate processes on one machine, each writing its own branch,
any number reading.

- Every read of a branch happens in one read transaction, so an agent sees
  one consistent state: its base snapshot, which never changes, and its own
  overlay. Work landed by others does not appear until the agent rebases.
- Checks take seconds and must not hold a lock. A commit is optimistic: read
  the branch at head counter *h*, apply the patch and check it in memory,
  then in one short write transaction confirm the head is still *h*, write the
  rows and increment it. If the head has moved, the commit is rejected as a
  stale fingerprint is rejected, and nothing is written. Normally one agent owns
  a branch, so this only catches mistakes.
- Landing is the same compare-and-swap on trunk head. Two lands can merge and
  check at once; the first to commit wins; the second finds trunk moved and
  redoes its merge and check against the new head, automatically, a bounded
  number of times. If the two branches changed the same declaration, the second
  gets a conflict, and its branch stays as it was. Trunk only ever moves to a
  snapshot that checked.
- A process that dies mid-transaction leaves nothing behind: SQLite releases
  its locks and rolls back the transaction. There are no lock files to clean up.
- Snapshots no open branch is based on and that are already exported can be
  collected; collection runs inside a write transaction.

## Queries

Commands that take a package also accept `<package>@<branch>`, `<package>@trunk`
(trunk head), `<package>@trunk:<version>` and `<package>@<branch>^` (the
branch's base snapshot), read from the store in memory instead of from files:
`bone check`, `bone test`, `bone run`, `bone build`, `bone contracts` with
target selection and `--calls`, `bone show`, `bone diff` (either side), `bone
patch` (which commits). Most of the code exists; what changes is that a package
is compiled from rows rather than from a directory, which `bone merge`
already does for its merged result.

The query surface is the existing target syntax plus one addition:

| Question | Command |
| --- | --- |
| By identity or name, with candidates when ambiguous | `bone show shop@b sem:1:…`, `bone show shop@b shop.prices::discount` |
| A declaration and what its contract depends on | `bone contracts shop@b <target>…` |
| …and what its body calls, one level | `bone contracts --calls shop@b <target>` |
| **Callers** (new): declarations whose body or contract names it | `bone callers shop@b <target>` |
| What this branch changed | `bone diff shop@b^ shop@b` |
| What landed since my base, as contract deltas | `bone diff --no-source shop@b^ shop@trunk` |
| Branches and their bases | `bone branch list shop` |

Dependencies and callers are computed by the compiler from the checked
package, as `bone contracts` computes them today, not stored. No general SQL
is exposed: the rows are Bone text, and every question an agent has asked so
far is about declarations, which the commands answer in program terms. If a
need for ad hoc queries appears, a read-only `bone store sql` can be added
then.

## Files and git

Files become an export and an import:

```sh
bone store init shop        # import shop/*.bone and bone.package as trunk 1
bone export shop            # write trunk head to shop/, formatted as bone fmt formats
bone export shop@b -o /tmp/b
bone import shop            # bring file edits made outside the store into trunk
```

`bone export` records the trunk version it wrote. `bone import` treats the
files as a branch based on that version and lands it, so edits made directly to
files and lands made in the store meet in a `bone merge`, never by overwriting.

**Recommendation: git keeps the history, of exports.** The store is a local
working area that replaces worktrees, not a version-control system. When work
lands, it is exported and committed with git as now; review, pull requests, CI
and the published repository are unchanged. Deleting the store loses only
unlanded branches. This is the smallest change that gets the concurrency
benefit, and it is reversible.

Alternative, the "Later" of C7: the store keeps history itself as a sequence of
landed patches with their contract deltas, and files and git commits are
renderings of it. Versioned trunk rows already give the store a local history,
so this stays open. It would replace git as the transport and need a remote
protocol, a review flow and a story for non-Bone files. It should wait until the
local store has been shown to help.

## Storage: SQLite (open)

The owner is not yet sure SQLite is the right choice; this section is the
proposal's recommendation, not a decision.

**Recommendation: SQLite, vendored as its public-domain amalgamation**
(`sqlite3.c`, `sqlite3.h`) in `third_party/sqlite/`, built as a static library
without `-Werror`, and linked into `bone` only. It adds no run-time dependency
and no install step.

What decides it is concurrency: atomic multi-process commits, readers that
never block a writer (WAL mode), crash recovery, and locks the operating system
releases when a process dies. Those are the parts of a store that are hard to
get right and easy to get subtly wrong; SQLite is among the most tested C code
there is. The rest (tables keyed by identity, versioned rows) is a few hundred
lines over it.

Alternative: a custom format, git-like: declaration texts as content-addressed
files, one manifest per branch and per trunk snapshot (identity → fingerprint,
file, order key), updated by writing a temporary file and renaming it, with an
`O_EXCL` lock file for the compare-and-swap. It needs no vendored code and can
be read with `cat`. Against it: a crashed process leaves its lock file behind,
which needs expiry or process checks; a commit that writes several files needs
its own journaling to be atomic; and every query reads whole manifests. Its cost
is review of our own concurrency code instead of a large, trusted vendored file.
The vendored file is about 250,000 lines that nobody here reviews, and adds about
twenty seconds to a clean build.

## What it does not do

- It is not a version-control system and has no remote: one machine, one store
  file, not on a network file system. Git stays the history and the transport.
- It holds Bone code and the manifest. Documentation, the specification and
  other files stay in git, and conflicts in them remain. Shared status files
  should still be updated by whoever lands, not by each agent.
- Two different changes to the same declaration still conflict; private
  declarations renamed are still a removal plus an addition; members have no
  identity. These are the limits of `bone merge`, inherited.
- No branches of branches, no notifications, no permissions between agents.

## Risks

- **Two sources of truth.** Someone edits the files while branches are open.
  Mitigation: `bone import` merges rather than overwrites; the exported version
  is recorded.
- **Check cost.** Each commit and land checks the whole package and runs
  behavior checks, a few seconds for 3,500 lines. Twenty agents committing often
  will queue CPU. Incremental checking, using contract fingerprints to skip
  dependents whose contracts are unchanged, is the later remedy, not part of
  the first slice.
- **Starvation.** A land whose check is slow can keep losing the race to faster
  ones. If measured, a land queue (lands take turns in order) replaces the
  retry loop.
- **Agents writing patches.** No experiment has yet tested whether agents
  write correct patches by identity (C6). The store depends on it.
- **Refactoring.** `bone patch` and `bone merge` read and write directories
  today; both must work on packages in memory. That is a real change to
  `compiler/patch.bone` and `compiler/merge.bone`, and should land first, on its own.

## The smallest useful first slice

1. `bone patch` and `bone merge` on in-memory packages (refactor, no new behavior).
2. The store: `bone store init`, trunk snapshots, branches as overlays, `bone
   branch new|list|drop`.
3. `<package>@<branch>` for `check`, `test`, `contracts`, `show`, `diff`, and
   `bone patch` as a checked commit with the compare-and-swap.
4. `bone land` (merge, check, compare-and-swap on trunk, retry), and `bone export`.

Not in the first slice: `bone import` of outside edits (re-run `init` while no
branch is open), `bone callers`, rebase with `--keep`, collection of old
snapshots, the contract-fingerprint warning on land, any history beyond trunk
versions. With the first slice a swarm works like this:

```sh
cd experiments/contract-review-3/packages
bone store init billing                             # once
bone branch new billing fix-rounding                # per agent, free
bone contracts --targets billing@fix-rounding billing.money::apply_rate
bone patch billing@fix-rounding change.patch        # checked commit
bone test billing@fix-rounding
bone land billing fix-rounding                      # merge, check, publish
bone export billing && git commit -am "…"           # by the coordinator
```

## How we would know it helps

Run the same multi-agent task both ways, protocol fixed in advance as in C5:
eight agents, eight maintenance tasks on one 3,500-line package from
`experiments/contract-review-3`, chosen so that some pairs touch the same
module or file and two pairs touch the same declaration or a dependency's
contract. Arm A: a worktree per agent, git, the `bone merge-file` driver, and
`bone check` after each merge. Arm B: a branch per agent in one store.

Record, per run: conflicts reported, split into real (same declaration, or a
semantic conflict) and false (different declarations); semantic conflicts that
reached trunk unchecked; wall time from start to all tasks landed; work redone
(agent turns and tokens spent on resets, re-reading, and conflict resolution);
and tool calls spent on setup. The store helps if false conflicts and setup go
to zero, no broken trunk occurs, and wall time and redone work drop, with real
conflicts reported no worse. If agents in arm B spend the savings fighting the
patch format, that counts against it.
