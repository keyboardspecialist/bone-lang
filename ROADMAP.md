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

## v0.2 is done when (owner, 2026-12-22)

- Internal authority is built, and `compiler/` uses it.
- Public functions of `compiler/` state real contracts, checked by
  `--evidence`.
- The host design for tools is in: streaming standard input, files over
  64 MiB, no 256-argument limit.

## Order of work (owner, 2026-12-22)

1. **Internal authority** ([docs/design/internal-authority.md](docs/design/internal-authority.md),
   decided 2026-12-19): minting in the declaring module, a root `Authority`,
   data on capabilities, narrowing by contracts, capabilities in callbacks and
   lambdas. `compiler/` first.
2. **Contracts that carry meaning**, starting in `compiler/` (2 of 36 public
   functions state one): public functions state `ensures` or say `ensures
   nothing`; an `inout` record's write set inferred, shown and declared;
   vacuous contracts are errors ([design](docs/design/contracts-that-carry-meaning.md), proposed).
3. **Static checks** ([docs/static-checks.md](docs/static-checks.md)): show
   call-site `requires` and ranges hold at compile time, no SMT, so that
   `diff` and `--evidence` stop flagging inputs no caller produces.
4. **Real programs:** the host design above, then `grep`, `wc`, `sort`,
   `uniq`, `cut`, `head`/`tail`, `sed`, each timed against the system tool;
   then `Float64` and `awk`.
5. **Contract tools:** methods in probes, then comparing two compilers
   ([docs/design/probes.md](docs/design/probes.md)); `bone merge` runs the
   behavior check and merges manifests; private declarations keep their
   identity through a rename; `bone diff` on `compiler/` back to about 4.5 s.

Language features the compiler needs are added as it finds them, each
designed, approved and specified first; next among them Swift's rule for
`try`, so one `try` covers every failing call in its operand.

## Later

- Hot reload: the host swaps in a new module between entry calls, refused
  when `bone diff` shows a contract broken.
- The command line rewritten in Bone.
- Limits: map keys whose type nests maps keyed by itself use stack per level;
  entry arguments nest at most 64 levels; Wasm memory never shrinks.
- **Declaration store** ([docs/declaration-store.md](docs/declaration-store.md)):
  many agents on one package without a worktree each.
- An optimizer (`-O`), when the language is feature complete; a native back
  end (LLVM ruled out).
- Solver-backed proofs, ghost state, units, concurrency, protocols, FFI and
  the rest of the specification's chapter "Later" and Appendix B.

## Decisions taken

- No formal validation regime: done means it works, has a test and the fast
  suite passes.
- The specification and the corpus's expected outputs are the reference, and
  no implementation is privileged (owner, 2026-12-15).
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
- The compiler is written in Bone, and the only C is the host that embeds it;
  the command line is rewritten in Bone eventually (owner, 2026-12-16). No
  Wasm GC; an optimizer waits until the language is feature complete.
- The specification's version is the language's (v0.1). Work happens on
  `v0.1-dev`; `master` moves with the owner's agreement.
