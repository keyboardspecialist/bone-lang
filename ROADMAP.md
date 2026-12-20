# Bone plan

Direction and order of work, one or two lines per item. Detail lives
elsewhere: rules in [docs/specification.typ](docs/specification.typ), designs
in [docs/design/](docs/design/) and `docs/`, results in `experiments/`, and
what is done in git and the tests. Keep this file short: when an item is
done, delete it.

## What Bone is for

A declaration's contract (types, effects, capabilities, `requires`, `ensures`,
refinements) should say what the code means compactly enough that an agent or
reviewer can work from the contract instead of the implementation. The code is
a product of its contract; a tool earns its place by answering how a contract
changed, how it is enforced, or whether the code honors it. Contracts must be
compact, trustworthy (honest about what is checked) and strong enough to carry
meaning. [docs/ai-native-workflow-notes.pdf](docs/ai-native-workflow-notes.pdf)
is the original vision; the specification narrowed it and rejects its process
layer (attestations, evidence envelopes, `bone verify`; Appendix B).

## Now: self-hosting

The focus (owner, 2026-12-15). Each language feature is designed in
`docs/design/`, approved by the owner, recorded in the specification, then
built in both back ends with programs in `tests/programs`.

1. **Language features the compiler needs**, as it finds them. Later:
   Swift's rule for `try`, so one `try` covers every failing call in its
   operand.
2. **The front end in Bone** (`compiler/`), compared with the C compiler on
   every corpus file (`tests/compiler_front_end.py`). Every check the C
   front end reports is ported, and the IR is built in Bone; both agree with
   C on the whole corpus (stages in `compiler/README.md`).
3. **A back end in Bone** that writes Wasm directly, without Binaryen
   ([docs/design/bone-wasm-backend.md](docs/design/bone-wasm-backend.md),
   decided 2026-12-16; its section 9 gives the stages, starting with
   `BoneIr` in Bone and module interface version 3). Bootstrap from a
   committed seed `compiler.wasm`, rebuilding until the output stops changing.
   The C back end is frozen and is deleted with the first seed; the C front
   end and the interpreter follow (design, section 10, item 6).
4. **Real tools** around it, each in both back ends and timed: `grep`, `awk`,
   `wc`, `sed`, `sort`, `uniq`, `cut`, `head`/`tail`, each compared with the
   system tool on the same inputs. First a host design: streaming standard
   input, files over 64 MiB, and no 256-argument limit. `awk` waits on
   `Float64`.
5. **Authority boundaries** in `bone.package` (`confine`, `deny`), checked in
   both front ends and reported by `bone diff` and `bone merge`
   (internal-authority design, section 6). Built now, beside the back end.

## Proposals waiting on the owner

- **Declaration store** ([docs/declaration-store.md](docs/declaration-store.md)):
  many agents on one package without a worktree each. To discuss: how many
  agents can work on the same source file without worktrees or git. Storage
  is open.
- **Static checks** ([docs/static-checks.md](docs/static-checks.md)): show
  call-site `requires` and ranges hold at compile time, no SMT; then an
  authoring experiment on semantic patches (C6).
- **Stronger contract enforcement** (noted 2026-12-15, not designed): the
  Bone compiler in `compiler/` is a C transliteration that states almost no
  contracts (2 of 36 public functions) and threads one `inout` context
  everywhere. Candidates: an `inout` record's write set inferred, shown and
  declared on public functions; public functions state `ensures` or say
  `ensures nothing`; vacuous contracts are errors. Private helpers stay free.

## Contract tools

`bone contracts`, `bone diff`, `bone patch` and `bone merge` are in and
specified. The thesis (C5) is measured in `experiments/`; three review
experiments so far, the third showing the report misleads on good changes
that break a contract only on inputs no caller produces (static checks
address that). Open:

- `bone merge` does not run the behavior check or merge manifests.
- `--evidence` and `bone diff` do not run methods, or functions taking a
  capability or function value.
- Contract clauses are compared as text; private declarations have no
  identity that survives a rename.

## Known gaps

- Wasm: map keys whose type nests maps keyed by itself still use stack per
  level; entry arguments nest at most 64 levels; `--max-steps` uses engine
  fuel, so step limits differ from the interpreter; memory never shrinks.
- Record-literal fields are evaluated in declaration order, not written
  order (record literals not yet decided).
- A trait clause cannot pass a `Self` value to a generic function.
- The interpreter still moves values the checker marked as moves (`local_use`
  and its validator); under value semantics both can go.
- `bone run` accepts at most 256 arguments.
- No Linux Wasm CI job (Binaryen's Linux release ships only a C++ static
  library).

## After v0.1

- **Internal authority** ([docs/design/internal-authority.md](docs/design/internal-authority.md),
  decided 2026-12-19): minting in the declaring module, a root `Authority`,
  data on capabilities, narrowing by contracts, capabilities in callbacks and
  lambdas. Built after the bootstrap; boundaries come first (Now, item 5).
- Hot reload: the host swaps in a new module between entry calls, refused
  when `bone diff` shows a contract broken; handing state over mid-run later.
- A mid-level IR of our own, when we want what Binaryen cannot do on linear
  memory (unboxing, eliding copies, removing redundant checks).
- A native back end; LLVM ruled out.
- Solver-backed proofs, ghost state, units, concurrency, protocols, FFI and
  the rest of the specification's chapter "Later" and Appendix B.

## Decisions taken

- No formal validation regime: done means it works, has a test and the fast
  suite passes.
- Until the bootstrap the interpreter defines the semantics; the Wasm backend
  is tested against it, and compiles the typed IR directly. After it, the
  specification and the corpus's expected outputs are the reference, and no
  implementation is privileged (owner, 2026-12-15).
- WebAssembly is the first target, not the only one. A second back end is when
  a shared lowered form is introduced.
- Failure is an effect (`fails<E>`, `try`, `recover`), not a value
  ([docs/failure.md](docs/failure.md)).
- Value semantics: data is copied, aggregates are immutable, mutation is local
  to `var` and `inout`; only capabilities are move-only. Type parameters range
  over data only.
- In Wasm every value is one 64-bit slot; memory is reference counted and
  reset per entry call.
- An entry point's non-capability parameters are the program's arguments, in
  order; a bad argument exits 2 before the program starts.
- The C compiler is deleted rather than kept as a benchmark, since a copy
  not kept up goes stale: the back end with the first seed, the front end and
  interpreter right after (owner, 2026-12-19). The Bone compiler is the
  product.
- Everything is rewritten in Bone eventually: `check`, `fmt`, `inspect`, the
  interpreter and the command line; the C left is the host that embeds the
  compiler (owner, 2026-12-16). No Wasm GC; an optimizer waits until the
  language is feature complete (design doc, section 10).
- The specification's version is the language's (v0.1). Work happens on
  `v0.1-dev`; `master` moves with the owner's agreement.
