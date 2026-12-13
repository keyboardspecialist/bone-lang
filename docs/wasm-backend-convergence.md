# Wasm backend convergence

**Status: migration plan, not current compiler behavior.**
Today `sol emit-wasm` selects scalar emission and `--represented` selects
represented emission. Both consume the same validated lowered program;
neither falls back to the other. This split let Sol deliver scalar control
flow before aggregate layout and runtime support were ready. It is not the
production architecture.

## End state

One ordinary `sol emit-wasm <package> -o <artifact.wasm>` compiles supported
scalar, aggregate, and mixed program bodies. Introducing an internal record
alongside scalar arithmetic does not change the command or the exported entry
signature. The compiler chooses Wasm locals or memory from the lowered types;
memory-free scalar emission remains possible without a scalar-only mode.

```text
checked Sol → concrete MIR and authenticated P3.6
            → Wasm target plan → shared semantic lowering
            → versioned artifact ABI → validated, owned artifact
```

- **Frontend and MIR** own language meaning: evaluation order, types, effects,
  ownership, layout recipes, calls, cleanup, and failure identities. The
  existing P3.6 validation boundary authenticates those relationships.
- **Target planning** consumes authenticated rows and resolves physical
  decisions: typed storage, edge transfers, frame and scratch layout, calling
  conventions, helpers and tables, and site-to-provenance indices. The plan
  references existing operations and routes by identity rather than copying
  MIR or reconstructing language eligibility from source shapes.
- **Semantic lowering** has one production implementation per operation
  family. Checked arithmetic behaves the same for parameters and projected
  record fields. Calls and edges follow authenticated continuations. Cleanup
  preserves the first failure and does not repeat an already executed drop.
  Compound assignment consumes the staged old value and replaces the target
  only on success. An unsupported operation fails at its real lowering or ABI
  boundary, not by triggering a retry with another emitter.
- **Artifact ABI, execution policy, and host authorization** are distinct.
  The ABI owns wrappers, exports, diagnostic encoding, and provenance.
  Execution policy owns step, depth, and allocation limits independently of
  storage choices. Host requirements do not themselves grant authority.
  The ordinary artifact stays import-free; internal aggregates do not require
  aggregate public parameters or a public host adapter.
- **Artifact production and publication** remain separate. Validate the module
  and its wire representation before returning owned bytes; failed compilation
  publishes no partial artifact and cannot replace an existing destination.

Use the represented emitter's existing layout and runtime machinery where it
fits, without inheriting its admission gates or physical conventions by
default. Keep direct scalar lowering as an internal storage strategy. Do not
hide two complete semantic builders behind an automatic selector or promote
the represented emitter before compatibility is established.

## Migration

1. **Share checked image `Int64` execution.** Both current builders call one
   production implementation for checked negation, addition, subtraction,
   multiplication, division and remainder, including compound-update
   execution. Delete the duplicate arithmetic, failure-precedence, and
   success-consumption decisions in the same patch. Preserve both emitters'
   authenticated compound binding and lifetime proofs, predicate lowering,
   existing failure sinks, artifact bytes and accounting. This change does
   not alter admission, CLI routing, ABI, or runtime defaults.
2. **Converge planning and control flow.** Move compound binding, function
   planning, CFG transfers, calls, writebacks, cleanup and resource policy
   into the common engine. Preserve both paths' verified behavior before
   removing either proof. Generalize predicates, statement failures
   (including guards), patterns and propagation through that machinery, not
   through additional source-shape recognizers.
3. **Retire independent builders.** First route the scalar compatibility
   surface through the common engine and its ABI adapter, then integrate the
   represented value operations and retire its whole-closure builder.
   Require executable compatibility on both surfaces, including existing
   negative cases, rollback, and private host isolation. Keep physical ABI
   adapters only where needed; an adapter must not contain its own language
   lowering.
4. **Cut over the ordinary command.** Decide and version the successor ABI,
   memory and diagnostic exposure, runtime defaults, and legacy
   compatibility window before switching. A transitional legacy flag may
   select an artifact convention, never a language subset. Do not silently
   substitute the represented path's current defaults for the scalar ones.

## Evidence required

The first cut must retain existing behavior and bytes, not merely pass a
new test. Run both live Wasm paths on the same checked arithmetic source and
verify the exact failure site when an earlier addition overflows before a
division by zero. Confirm recovery on the same instance. Preserve the
published compound-call and branch-join behavior, including the staged value
across an RHS write, pending failure, ordered cleanup and success-only
replacement. Preserve the mixed record/scalar helper, resource and allocation
rollback, existing negatives, and the exact published artifact comparisons.
These are focused developer checks, not a reopening of formal validation.

At cutover, compile a mixed program with the ordinary command: a numeric
entry stages a compound update across a call to a division helper that uses
an internal record. On one instance demonstrate success, helper division
failure, update overflow, and recovery. Check typed field ordering, exact
sites and cleanup against MIR and the interpreter where admitted. Retain
unmodified scalar and represented compatibility witnesses, and state any
remaining unsupported operations explicitly.

The migration is finished when mixed programs run via the ordinary command,
the two old whole-program builders are gone, and versioned artifacts,
resource limits, rollback, deterministic output and host isolation retain
their documented guarantees. This plan does not mark P4.4, P4.5, P5, or
formal validation complete.
