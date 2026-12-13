# Specification review: what to keep, simplify, defer, or cut

Review of `docs/specification.typ` (v0.2, December 12, 2026 revision; line
numbers refer to that file) against the test in `ROADMAP.md` "What Sol is
for": does a feature make contracts more compact, more trustworthy, or
stronger, or is it needed to write real programs at all? Decisions already
taken are treated as fixed: value semantics with `borrow`/`inout` and no
reference values; WebAssembly as the only target, with every aggregate an
immutable heap object; failure as an effect (`docs/failure.md`); no
solver-backed proof in the near term; a standard library mostly written in
Sol on a few intrinsics.

Status was checked against the compiler on `v0.1-dev` (`src/lexer.c`
keywords, the parser and checkers, and `./build/sol check` on scratch
programs), not against the specification's own status notes.

## Summary

- **Features inventoried:** 186 rows (plus one "being replaced" row for typed
  errors, `Result`, `Option` and `?`).
- **Implemented:** 60 fully, 20 partly, 105 specification only (one row is narrative).
- **Recommended cut:** 76. **Defer:** 24. **Simplify:** 29. **Keep:** 57.
- Most cuts are Rust systems baggage (affine moves, lifetimes, `Drop`,
  `Send`/`Share`, `unsafe`, allocators, native ABI) and the proof,
  concurrency and distributed-systems layers, none of which pass the test
  under the decisions already taken.
- Seven implemented or partly implemented features are recommended for cut or replacement
  (`region`, `modify`, uninitialized `var`, `open enum`, `edition`, exact
  handlers, `function Type.name` declarations), so cutting removes code too.

### Most valuable cuts, most valuable first

1. **OWN-1, OWN-2, OWN-26** Affine-by-default values, moves, deterministic destruction and `Copy`: restate the model as value semantics (data is copied; only capabilities need tracking).
2. **OWN-3, TYP-26, TYP-27, OWN-4** Lifetime parameters, `View`, `Slice`, inferred borrow regions: there are no reference values.
3. **CON-9, CON-10, CON-17, CON-18, TYP-40, TYP-41** Ghost state, lemmas, proof modes, SMT, proof caches, dependent types: no prover is coming; this text makes every reader think one is.
4. **CONC-3 to CONC-10, EFF-15** Actors, channels, protocol typestate, transactions, outbox events, durable workflows, supervision, timeouts and retry (the specification's section 7, apart from structured concurrency, which is deferred).
5. **OWN-19, OWN-20, RT-8, CON-13** `unsafe` blocks, raw pointers, `from_raw_parts`, C FFI, `assume_refined`: the host-import capability is the only boundary Wasm needs.
6. **RT-9 to RT-12** Native backends, runtime profiles, `@repr`/native ABI, MIR.
7. **OWN-21, OWN-22, CON-20, TYP-29** Cost contracts, `resources {}` clauses, real-time and heap-free profiles.
8. **OWN-15, OWN-13, OWN-11** `region`, `modify`, uninitialized `var`: implemented, add concepts, and do nothing value semantics needs.
9. **OWN-16, OWN-17, OWN-18, OWN-23, OWN-24** `Drop`/`close`, interior-mutability cells, `Send`/`Share`, allocator capabilities, `memory.pin`.
10. **EFF-10, then EFF-9** General algebraic handlers now; exact handlers once capability interfaces land.
11. **TYP-20, TYP-19, TYP-21** Trait objects with `dynamic`, associated items, const/higher-kinded generics.
12. **AI-1, AI-6, AI-8** Intent blocks, change-evidence envelopes, a full public semantic IR: unchecked prose and infrastructure that `sol contracts` already replaces.

### Where the second reviewer disagrees

The inventory was written by one reviewer and checked by a second. The second
agrees with the recommendations except these, where the row's recommendation
should not be taken at face value:

- **RT-3 (drop `--i64` scalar entries): keep.** A pure function called with
  integers is the simplest thing a host can do with a built module, the Wasm
  example depends on it, and most of the program corpus is written that way.
- **TYP-4 (no tuples in public signatures): keep tuples as they are.** The
  rule would be new language surface to police a style choice; the contract
  view already makes a signature full of `.0` look bad.
- **TYP-12 (merge distinct types into refined types): cosmetic, low value.**
  Both exist and work. Merge only if the spelling bothers you.
- **EFF-7 (`authority { result derives_from p }`): decide together with
  capability interfaces, not before.** It is implemented, and it is what lets a
  function return a capability at all; "defer" here would mean removing
  working code that the replacement design may still need.
- **AI-9 (stop versioning `sol inspect`): agree, and it is worth deciding
  soon,** because every change to the checked program's shape currently costs
  a new schema version.

## How to read the tables

- **Status:** *implemented*, *partly* (what part), or *spec only*.
- **From:** where the feature was recognizably taken from; *common* when it is
  not attributable; *original* when it seems to be Sol's own.
- **Cost:** implementation size (S/M/L), then what it asks of users.
- **Recommendation:** keep / simplify (to what) / defer / cut, with one
  sentence of reasoning.
- **Decision:** for the owner to mark.

## Being replaced

| ID | Feature | Spec location | Status | From | Cost | Recommendation | Decision |
| --- | --- | --- | --- | --- | --- | --- | --- |
| FAIL-1 | Typed errors `Result<T, E>`, `Option<T>` as built-ins, `?`, `ok`/`err`/`some`/`none`, `success =>`/`failure =>` postconditions, `.or_error`/`.map_error`, `Option`/`Result` in the host profile and grammar | Optionality and Absence L519; Typed Errors L823; contract outcomes L920; host profile L1236; grammar L2118; also examples L334, L567, L831 | implemented | Rust, Swift | — | **Being replaced** by failure as an effect (`docs/failure.md`); not reviewed here. | n/a |

## 1. Syntax and source model

| ID | Feature | Spec location | Status | From | Cost | Recommendation | Decision |
| --- | --- | --- | --- | --- | --- | --- | --- |
| SYN-1 | Canonical lexical rules: braces, no semicolons, 4-space indent, trailing commas on multiline | Lexical and Formatting Rules L356–362 | partly: indentation and spacing normalized; trailing-comma rule not enforced | Go (gofmt) | S; none | **Keep:** one spelling per program keeps diffs and fingerprints meaningful. | [ ] cut  [ ] keep  [ ] defer |
| SYN-2 | Restricted identifier profile against Unicode confusables | L358; Security Model L1716 | spec only | common (Rust lints, UAX #39) | M; none | **Simplify** to ASCII-only identifiers: removes the whole problem for the price of one lexer rule. | [ ] cut  [ ] keep  [ ] defer |
| SYN-3 | Comments `//`, `/* */` nested, `///` doc comments | L364 | implemented | Rust | S; none | **Keep:** needed to write real programs. | [ ] cut  [ ] keep  [ ] defer |
| SYN-4 | Single formatter, `sol fmt` (`--check`, `--stdout`) | L363–368 | implemented (no width reflow or sorting) | Go, Rust | M; none | **Keep:** canonical text is what makes declaration fingerprints and merges stable. | [ ] cut  [ ] keep  [ ] defer |
| SYN-5 | Mandatory global declaration ordering | Declaration Ordering L370–390; open question 12 L1872 | spec only (under reconsideration) | original | M; must memorize order | **Cut:** stable IDs already make order irrelevant, and sorting churns diffs. | [ ] cut  [ ] keep  [ ] defer |
| SYN-6 | `edition 2027` declaration and edition semantics | L384, Packages and Editions L1180, grammar L2057 | partly: parsed and accepted, no effect | Rust | S; one more line per file | **Cut:** pre-1.0 with no ecosystem, editions only add a version axis (the spec itself says compatibility does not override clarity, L280). | [ ] cut  [ ] keep  [ ] defer |
| SYN-7 | Expression-oriented `if`/`match`/blocks; final expression is the value | Expressions and Statements L392–403 | implemented | ML, Rust | S; none | **Keep:** lets contracts and initializers be single expressions. | [ ] cut  [ ] keep  [ ] defer |
| SYN-8 | String interpolation `"Frozen: {reason}"` | L399 | spec only (braces currently print literally) | Swift, Kotlin | S; none | **Defer**, but decide now whether `{` in literals is reserved, since today it silently prints `{x}`. | [ ] cut  [ ] keep  [ ] defer |
| SYN-9 | Digit separators `1_000` | L402 | implemented | common | S; none | **Keep:** free. | [ ] cut  [ ] keep  [ ] defer |
| SYN-10 | Method declarations `function Money.add(self: …)` with dot-call sugar | Functions and Methods L425–436 | partly: declaration parses; `a.add(b)` fails, `M.add(a, b)` hits internal error SOL-INTERNAL-003 | Go, Swift | M; two call forms | **Simplify** to dot-call on any function whose first parameter is `self` of a type in the same module, and fix or remove the qualified form. | [ ] cut  [ ] keep  [ ] defer |
| SYN-11 | Extension methods as namespaced imports | L425, L443, L445 | spec only | C#, Kotlin | M; lookup rules | **Cut:** a free function says the same thing without a second lookup mechanism. | [ ] cut  [ ] keep  [ ] defer |
| SYN-12 | Limited overload resolution | L425 | spec only (no overloading exists) | common | M; resolution rules | **Cut:** one name, one declaration keeps stable identity and contract lookup trivial. | [ ] cut  [ ] keep  [ ] defer |
| SYN-13 | Named arguments, evaluated in formal-parameter order | L427; open question 11 L1871; L1293 | implemented | Swift, Python | S; surprising evaluation order | **Simplify:** require named arguments in declaration order (ROADMAP step 8), so written order is execution order. | [ ] cut  [ ] keep  [ ] defer |
| SYN-14 | Lambda expressions (`lambda_expr`) | Grammar L2102; "closures not on the plan" L1736 | spec only (no syntax defined) | common | M; capture rules | **Defer:** List/Map APIs will want them, but capture under value semantics needs its own short design. | [ ] cut  [ ] keep  [ ] defer |
| SYN-15 | `using x = …` scoped resource binding | L673, L2021–2022, grammar L2096 | spec only | C#, Python `with` | M; resource concept | **Cut:** there are no user resources to close under immutable heap values. | [ ] cut  [ ] keep  [ ] defer |
| SYN-16 | `emit` / `emit commit` statement | L1965, grammar L2096 | spec only | original (outbox pattern) | M; event concept | **Cut:** an event is a capability call; a statement form adds nothing. | [ ] cut  [ ] keep  [ ] defer |
| SYN-17 | Statement/expression split for effectful forms (assignment, spawn, transaction control are statements) | L394 | partly: assignment, `panic`, `require`, loops are statements | original | S; none | **Keep** for what exists; the rest falls with the cut features. | [ ] cut  [ ] keep  [ ] defer |
| SYN-18 | Record update `account with { balance = … }` | L906 | spec only (parse error) | OCaml, F# | S; none | **Keep** (build soon): with immutable records it is the compact way to state "everything else unchanged" in an `ensures`. | [ ] cut  [ ] keep  [ ] defer |
| SYN-19 | Variant test `account.state is active` | L898 | spec only (unresolved name) | C#, Kotlin | S; none | **Keep** (build soon): makes state preconditions one line instead of a `match`. | [ ] cut  [ ] keep  [ ] defer |

## 2. Types and data

| ID | Feature | Spec location | Status | From | Cost | Recommendation | Decision |
| --- | --- | --- | --- | --- | --- | --- | --- |
| TYP-1 | Nominal records | Records, Enums, and Tuples L477–480 | implemented | common | S; none | **Keep:** basic data. | [ ] cut  [ ] keep  [ ] defer |
| TYP-2 | Enums with typed payloads, closed, exhaustive matching | L477–485 | implemented | ML, Rust | M; none | **Keep:** domain states in types make contracts shorter. | [ ] cut  [ ] keep  [ ] defer |
| TYP-3 | `open enum` requiring a fallback arm | L477, L486, L606 | implemented | Swift `@unknown default`, Rust `#[non_exhaustive]` | S; extra concept | **Cut:** it only matters across separately versioned packages and wire schemas, neither of which exist. | [ ] cut  [ ] keep  [ ] defer |
| TYP-4 | Structural tuples, arity 2–16, `.0` projections | L489–501 | implemented | ML, Rust | M; none | **Simplify:** forbid tuples in public signatures (the spec already says SHOULD, L489), since `result.0` in a contract carries no meaning. | [ ] cut  [ ] keep  [ ] defer |
| TYP-5 | Integer family `Int8`–`Int128`, unsigned, `IntSize`/`UIntSize`, `BigInt` | Primitive Types L463 | partly: `Int64` only | Rust | L; choose widths, casts | **Simplify** to `Int64` (plus `Byte` when `Bytes` lands); pointer-sized integers are meaningless without pointers. | [ ] cut  [ ] keep  [ ] defer |
| TYP-6 | `Float16`/`Float32`/`Float64` with explicit NaN | L464 | spec only | common | M; NaN rules | **Defer**, and then only `Float64`. | [ ] cut  [ ] keep  [ ] defer |
| TYP-7 | `Decimal<Scale>` and arbitrary decimal | L465 | spec only | C#, SQL | M; scale types | **Defer:** fits business logic, but not before the data layer. | [ ] cut  [ ] keep  [ ] defer |
| TYP-8 | `Bool` | L466 | implemented | common | S | **Keep.** | [ ] cut  [ ] keep  [ ] defer |
| TYP-9 | `Text` (immutable Unicode, no integer indexing) and `Bytes` | L467 | partly: `Text` literals and equality only; no `+`, no length; `Bytes` absent | Swift | M; none | **Keep** `Text` (data layer, ROADMAP step 7); **defer** `Bytes`. | [ ] cut  [ ] keep  [ ] defer |
| TYP-10 | `Rune` and grapheme operations with locale data | L468, L1684 | spec only | Go, Swift | M; Unicode concepts | **Defer.** | [ ] cut  [ ] keep  [ ] defer |
| TYP-11 | `Never` and `Unit` | L469 | implemented | common | S | **Keep.** | [ ] cut  [ ] keep  [ ] defer |
| TYP-12 | Distinct types `type UserId = distinct Uuid` | Distinct and Refined Types L505–517 | implemented | Haskell `newtype`, Ada | S; explicit wrap | **Simplify:** merge with TYP-13 as a refined type without a predicate (see Overlaps). | [ ] cut  [ ] keep  [ ] defer |
| TYP-13 | Refined types `type Age = refined Int64 where 0 <= self <= 150`, generic refined types, checked at construction | L505–517 | implemented (runtime check at construction) | Liquid Haskell, SPARK/Ada predicates | M; predicates | **Keep:** the most compact contract there is: stated once, checked everywhere. | [ ] cut  [ ] keep  [ ] defer |
| TYP-14 | Refinement by named predicate `refined Text using email.is_valid` | L511, L517 | spec only (parse error) | original | S | **Cut:** `where email.is_valid(self)` already says it. | [ ] cut  [ ] keep  [ ] defer |
| TYP-15 | Inline refinements on fields and parameters `quantity: Quantity where quantity > 0` | L324, L333, L517 | spec only (parse error) | Liquid Haskell, F* | M; third place for predicates | **Cut** for parameters (`requires` says the same); record-field invariants **defer** to a type-level `where` on the record. | [ ] cut  [ ] keep  [ ] defer |
| TYP-16 | Generics: first-order type parameters on records, enums, refined/distinct types, functions; complete explicit application | Type-System Strategy L455; Generics L531–533 | implemented | common | M; none | **Keep:** needed for `List<T>`/`Map<K, V>` in a Sol-written library. | [ ] cut  [ ] keep  [ ] defer |
| TYP-17 | Traits with explicit implementations, single inline bound `<T: Display>`, static dispatch | L535–553 | implemented (nongeneric traits, one bound, no defaults) | Rust, Haskell | M; trait concept | **Keep** for operations on data (equality, ordering, display); not for providers (see Overlaps). | [ ] cut  [ ] keep  [ ] defer |
| TYP-18 | Trait coherence / orphan rule | L533 | spec only (no packages) | Rust | S; rule to learn | **Defer** to packaging (ROADMAP step 9). | [ ] cut  [ ] keep  [ ] defer |
| TYP-19 | Associated types, constants and effects in traits | L551 | spec only | Rust | L; type-level programming | **Cut:** no Sol-written library needs them for List/Map. | [ ] cut  [ ] keep  [ ] defer |
| TYP-20 | Trait objects `dynamic Trait` with ABI-stable dispatch | L551 | spec only | Rust `dyn` | L; second dispatch model | **Cut:** monomorphization plus function values cover it, and there is no native ABI to stabilize. | [ ] cut  [ ] keep  [ ] defer |
| TYP-21 | Multiple bounds, defaults, variance, higher-kinded, lifetime and const parameters, polymorphic recursion | L455, L553 | spec only | Rust, Haskell | L; type-system expertise | **Cut:** none makes a contract shorter or stronger. | [ ] cut  [ ] keep  [ ] defer |
| TYP-22 | `Array<T, N>` with compile-time natural `N` | Collections L578 | spec only | Rust | L; const generics | **Cut:** fixed contiguous arrays are a layout concern Wasm aggregates do not have. | [ ] cut  [ ] keep  [ ] defer |
| TYP-23 | `Vector<T>` growable owned collection | L579 | spec only | Rust `Vec` | M; mutable collection | **Cut:** immutable `List<T>` covers it under value semantics. | [ ] cut  [ ] keep  [ ] defer |
| TYP-24 | `List<T>` persistent immutable list | L580 | spec only (planned, ROADMAP step 7) | Clojure, Scala, ML | M; none | **Keep:** needed for real programs and for contracts over data. | [ ] cut  [ ] keep  [ ] defer |
| TYP-25 | `Map<K, V>`, ordered or hashed with exposed ordering | L581 | spec only (planned) | common | M; none | **Simplify** to one insertion-ordered immutable map (as ROADMAP step 7 says). | [ ] cut  [ ] keep  [ ] defer |
| TYP-26 | `View<T>` borrowed read-only sequence with inferred lifetime | L582 | spec only | Rust `&[T]` | L; lifetimes | **Cut:** a borrowed view is a reference value. | [ ] cut  [ ] keep  [ ] defer |
| TYP-27 | `Slice<T>`, mutable slices requiring exclusivity | L583 | spec only | Rust | L; aliasing rules | **Cut:** same reason as TYP-26. | [ ] cut  [ ] keep  [ ] defer |
| TYP-28 | `Stream<T, E>` effectful async sequence | L584 | spec only | Rust `Stream`, Kotlin `Flow` | L; async | **Cut** with concurrency. | [ ] cut  [ ] keep  [ ] defer |
| TYP-29 | Eager / lazy / streaming distinction; allocation visible in change reports | L588 | spec only | Rust iterators | M; three iteration modes | **Cut:** one eager model is enough when allocation is not a contract. | [ ] cut  [ ] keep  [ ] defer |
| TYP-30 | Units and dimensions `let speed: Meter / Second` | Units, Dimensions, and Currency L555–570 | spec only | F# units of measure | L; dimensional algebra | **Cut:** distinct types give the domain safety that matters for business logic at a fraction of the cost. | [ ] cut  [ ] keep  [ ] defer |
| TYP-31 | Currency in numeric types `Money<USD>`, `125.00 USD` literals | L566–570; L381, L402 | spec only | original | L; literal suffixes | **Cut** from the language; a library `Money` with a distinct currency field covers it. | [ ] cut  [ ] keep  [ ] defer |
| TYP-32 | Recursive patterns: `_`, literals, bindings, variants, tuples, `Type { field = pattern }` | Pattern Matching L590–600 | implemented | ML, Rust | M; none | **Keep.** | [ ] cut  [ ] keep  [ ] defer |
| TYP-33 | Pure match guards `pattern if cond =>` | L594–604 | implemented | ML, Rust | S | **Keep.** | [ ] cut  [ ] keep  [ ] defer |
| TYP-34 | Exhaustiveness and usefulness with fixed analysis budgets | L606 | implemented | ML, Rust | M | **Keep:** exhaustiveness is a free, always-true contract. | [ ] cut  [ ] keep  [ ] defer |
| TYP-35 | Zero-arm `match` on uninhabited enums, type `Never` | L606, L2125 | implemented | Haskell `EmptyCase`, Rust | S | **Keep:** already built, costs nothing. | [ ] cut  [ ] keep  [ ] defer |
| TYP-36 | Nested payloadless variant spelled `variant()`; bare name binds | L592, L2125 | implemented | original | S; a rule to learn | **Keep:** prevents accidental catch-all bindings. | [ ] cut  [ ] keep  [ ] defer |
| TYP-37 | Rest, or, range, refined, protocol-state and reference patterns | L608 | spec only | Rust | M | **Simplify:** or-patterns and range patterns later; cut refined, protocol-state and reference patterns. | [ ] cut  [ ] keep  [ ] defer |
| TYP-38 | Structural equality `==` on records, enums, tuples | L489, L501 | implemented | common | S | **Keep:** contracts compare values. | [ ] cut  [ ] keep  [ ] defer |
| TYP-39 | Inference boundary: locals inferred, public signatures explicit | Type Inference Boundaries L610–612; L291 | implemented | Rust, Haskell | S; signatures | **Keep:** public signatures are the contract view. | [ ] cut  [ ] keep  [ ] defer |
| TYP-40 | Layered type system with a proof layer: proof terms, propositions, erasure boundaries | L451–453 | spec only | F* | L; proof concepts | **Cut:** no prover is planned; it makes the base type system look provisional. | [ ] cut  [ ] keep  [ ] defer |
| TYP-41 | Value-dependent / dependent typing fragment | L453; open question 1 L1861 | spec only | Idris, F* | L | **Cut:** refined types plus runtime contracts are the chosen path. | [ ] cut  [ ] keep  [ ] defer |

## 3. Ownership, mutation and memory

| ID | Feature | Spec location | Status | From | Cost | Recommendation | Decision |
| --- | --- | --- | --- | --- | --- | --- | --- |
| OWN-1 | Values affine by default: consumed at most once unless `Copy` or borrowed | Ownership Model L618; Key Decisions L197 | partly: only capabilities, function values, generic `T` and types containing them are affine; records, enums, `Text` copy structurally (`src/ownership.c` `copy_dependencies_hold`) | Rust | L; move errors | **Cut** as stated, and restate as value semantics: data copies; only capabilities (and function values until ROADMAP step 7) are tracked. | [ ] cut  [ ] keep  [ ] defer |
| OWN-2 | Moves invalidate the source; deterministic destruction at scope exit | L618 | partly: interpreter frees storage in reverse order; Wasm bump-allocates and resets per entry | Rust RAII | M; destruction order | **Cut:** destruction of immutable values is unobservable, so it should not be language semantics. | [ ] cut  [ ] keep  [ ] defer |
| OWN-3 | Explicit lifetime/region parameters `View<'data, T>` | L620–627 | spec only | Rust | L; lifetimes | **Cut:** there are no reference values to relate. | [ ] cut  [ ] keep  [ ] defer |
| OWN-4 | Inferred borrow regions and escape analysis | L620, L612, L1570 | partly: loans scoped to one call | Rust NLL | L | **Cut** beyond call-scoped `borrow`/`inout`, which already is the whole model. | [ ] cut  [ ] keep  [ ] defer |
| OWN-5 | `borrow T` parameter mode | Borrow Categories L637 | implemented | Swift `borrowing` | M; one keyword | **Keep** (decision taken). | [ ] cut  [ ] keep  [ ] defer |
| OWN-6 | `inout T` parameter mode, copy-in/copy-out on success | L638, L629 | implemented | Swift `inout` | M; one keyword | **Keep** (decision taken); add the call-site marker from ROADMAP step 8. | [ ] cut  [ ] keep  [ ] defer |
| OWN-7 | `Owned T` parameter mode | L639 | spec only (parse error) | Rust by-value, Swift `consuming` | S; third mode | **Cut:** passing by value already means this under value semantics. | [ ] cut  [ ] keep  [ ] defer |
| OWN-8 | `shared T` reference-counted ownership | L640 | spec only | Rust `Rc`/`Arc` | M; sharing concept | **Cut:** immutable heap values are already shared freely by the runtime. | [ ] cut  [ ] keep  [ ] defer |
| OWN-9 | `handle<Resource>`: opaque resource with protocol operations and deterministic close | L641 | spec only | Rust, original | L; resource lifecycle | **Cut:** host resources are capabilities. | [ ] cut  [ ] keep  [ ] defer |
| OWN-10 | Path-sensitive partial moves, prefix-overlap projected loans, field-disjoint borrows | L629; L1289 | implemented | Rust borrow checker | L; borrow errors | **Simplify** to what `inout` aliasing and capability tracking need once OWN-1 is restated; most of it exists only for affine data. | [ ] cut  [ ] keep  [ ] defer |
| OWN-11 | Uninitialized `var x: T` with definite-initialization analysis | Bindings and Mutation L411; L629 | implemented | Java, Swift, Rust | M; init errors | **Cut:** expression-valued `if`/`match` already initialize in one step. | [ ] cut  [ ] keep  [ ] defer |
| OWN-12 | `let` immutable, `var` mutable locals | L407–408 | implemented | Swift, Rust | S | **Keep.** | [ ] cut  [ ] keep  [ ] defer |
| OWN-13 | `modify x { … }` scoped mutation of an immutable binding | L409–421; L629 | implemented | original | M; fourth mutation form | **Cut:** `var` and `inout` already express local and caller-visible mutation. | [ ] cut  [ ] keep  [ ] defer |
| OWN-14 | Field assignment on `var` records and checked compound assignment `+=` | L410, L412, L629 | implemented | common | S | **Keep:** needed for real programs; it is local copy-and-update. | [ ] cut  [ ] keep  [ ] defer |
| OWN-15 | Lexical `region frame { … }` and arena allocation `in = frame` | Regions and Arenas L645–658 | partly: label-only block that rejects affine escape; no allocation | Cyclone, ML Kit, Rust arenas | M; region concept | **Cut:** memory belongs to the runtime; the implemented block only restricts capabilities. | [ ] cut  [ ] keep  [ ] defer |
| OWN-16 | `Drop` destructors and fallible `close()` | Destructors and Cleanup L660–664 | spec only | Rust `Drop` | M; cleanup rules | **Cut:** no user resources, no observable destruction. | [ ] cut  [ ] keep  [ ] defer |
| OWN-17 | Interior mutability via cell/synchronization types | Interior Mutability and Sharing L666–676 | spec only | Rust `Cell`/`RefCell`/`Mutex` | L | **Cut:** no aliasing, so nothing to make interior. | [ ] cut  [ ] keep  [ ] defer |
| OWN-18 | `Send`/`Share` marker traits, manually implemented with proof or `unsafe` | L668; Race Safety L1098 | spec only | Rust `Send`/`Sync` | M; marker traits | **Cut:** immutable values are always safe to share. | [ ] cut  [ ] keep  [ ] defer |
| OWN-19 | `unsafe` as effect and block with `assume`/`establish` | Unsafe Code L678–691; L294, L2153 | spec only | Rust `unsafe` (assume/establish original) | L; audit burden | **Cut:** Wasm memory is sandboxed and the host import is the only trust boundary. | [ ] cut  [ ] keep  [ ] defer |
| OWN-20 | Raw pointers and `Slice.from_raw_parts` | L680, L687 | spec only | Rust | L | **Cut:** no pointers in the value model. | [ ] cut  [ ] keep  [ ] defer |
| OWN-21 | Runtime profiles `general`/`bounded`/`heap_free`/`real_time` | Real-Time and Allocation Profiles L693–695 | spec only | SPARK Ravenscar, Rust `no_std` | L; profile rules | **Cut:** embedded and real-time are not targets. | [ ] cut  [ ] keep  [ ] defer |
| OWN-22 | `resources { stack <= 2 KiB heap == 0 B worst_case_time <= 200 us }` clause | L697–708; L1987; grammar L2068 | spec only | original | L; unverifiable numbers | **Cut:** with every aggregate on the heap these claims can be neither met nor checked. | [ ] cut  [ ] keep  [ ] defer |
| OWN-23 | Allocator capability `memory.allocate<allocator>` | L744–746; Appendix B L2138 | spec only | Zig allocators | M; extra parameter everywhere | **Cut:** allocation is the runtime's business. | [ ] cut  [ ] keep  [ ] defer |
| OWN-24 | `memory.pin` effect | L875; L2139 | spec only | Rust `Pin` | M | **Cut:** nothing moves addresses the program can see. | [ ] cut  [ ] keep  [ ] defer |
| OWN-25 | Observable cleanup ordinals (unstable interpreter hook) | L664; L1295 | implemented (internal test hook) | original | S | **Cut** from the specification: an interpreter test detail, not language. | [ ] cut  [ ] keep  [ ] defer |
| OWN-26 | `Copy` as a trait | L618, L668 | spec only (copyability is structural; `T: Copy` is an unresolved bound) | Rust | S; marker trait | **Cut:** copyability is structural and data is always copyable. | [ ] cut  [ ] keep  [ ] defer |

## 4. Effects and capabilities

| ID | Feature | Spec location | Status | From | Cost | Recommendation | Decision |
| --- | --- | --- | --- | --- | --- | --- | --- |
| EFF-1 | Effect row on every function type; `effects { … }`, `pure` | Why Effects Are in Function Types L712–734 | implemented | Koka | M; one clause per public function | **Keep:** the core of the contract surface. | [ ] cut  [ ] keep  [ ] defer |
| EFF-2 | Public functions must declare effects; private rows inferred by SCC fixed point | L716, L751 | implemented | Koka | M | **Keep.** | [ ] cut  [ ] keep  [ ] defer |
| EFF-3 | Row polymorphism (open rows, row variables) | Effect Rows and Polymorphism L736–749 | partly: one trailing `effects E` on free functions, authority-free only | Koka | L; row variables | **Simplify** to the one callback row parameter, extended to carry `fails<E>` and capability effects (ROADMAP step 8). | [ ] cut  [ ] keep  [ ] defer |
| EFF-4 | Effects parameterized by capability `network.call<gateway>`; no static authority roots | L729, L753 | implemented (atom names are free-form) | original (Koka + object capabilities) | M; naming effects | **Keep:** it is what makes authority visible in a signature. | [ ] cut  [ ] keep  [ ] defer |
| EFF-5 | Capability declarations, `capability T` parameters, `Self` effects on members | Capabilities L755–770 | implemented | object capabilities (E, Pony) | M; capability concept | **Keep.** | [ ] cut  [ ] keep  [ ] defer |
| EFF-6 | May-origin authority root sets with conservative expansion | L772–776; L1855 | implemented | original | M; none (internal) | **Keep** in the implementation, **move** out of the language specification. | [ ] cut  [ ] keep  [ ] defer |
| EFF-7 | `authority { result derives_from p }` on capability-returning functions | L778–780; grammar L2074 | implemented (1 corpus program uses it) | original | M; extra clause | **Defer:** returning capabilities is rare; reintroduce only when a real program needs it. | [ ] cut  [ ] keep  [ ] defer |
| EFF-8 | Capability wrappers `capability R derives_from source: capability FS { … }` | L782–792 | implemented | object-capability attenuation (E caretaker) | M | **Simplify:** fold into the planned capability interfaces (ROADMAP step 8) as "implement this interface from that source". | [ ] cut  [ ] keep  [ ] defer |
| EFF-9 | Exact capability-backed handler `handle clock.read<clock> with fixed { … }` | Effect Handling L794–819 | implemented | Koka (narrowed) | M; handler concept | **Cut** once capability interfaces land: passing a different capability does the same job without a second mechanism. | [ ] cut  [ ] keep  [ ] defer |
| EFF-10 | General algebraic handlers, resumptions, row transformation | L796, L821; open questions L1854, L1870 | spec only | Koka, Eff | L; continuations | **Cut:** test doubles, the stated use, are served by capabilities. | [ ] cut  [ ] keep  [ ] defer |
| EFF-11 | `panic` effect and statement `panic "msg"` | Panic and Unreachable States L839–843 | implemented | original (Koka `exn`-like) | S | **Keep:** defects must show in the row. | [ ] cut  [ ] keep  [ ] defer |
| EFF-12 | `diverge` effect; loops need `decreases` unless `diverge` | L930; Appendix B L2136 | implemented (recursion not yet covered) | Koka `div`, F* | S; annotation | **Keep:** "terminates" is part of a trustworthy contract. | [ ] cut  [ ] keep  [ ] defer |
| EFF-13 | `require cond else { … }` guard with `Never` fallback | L843 | implemented | Swift `guard` | S | **Keep:** pairs naturally with `fail`. | [ ] cut  [ ] keep  [ ] defer |
| EFF-14 | `unreachable because { predicate }` with an unproved obligation | L843–849 | implemented (predicate erased; reaching it is a runtime error) | Dafny-flavored, original | S | **Simplify** to plain `unreachable` (a panic): the `because` predicate is never checked or proved, so it is an untrustworthy claim. | [ ] cut  [ ] keep  [ ] defer |
| EFF-15 | Cancellation, timeout `within 500 ms { }`, retry requiring `Idempotent` proof | Cancellation, Timeout, and Retry L851–862 | spec only | Go `context`, original | L | **Cut** with concurrency. | [ ] cut  [ ] keep  [ ] defer |
| EFF-16 | Standard effect taxonomy (observation, nondeterminism, I/O, state, concurrency, resources, failure, boundary) | Standard Effect Categories L864–879; Appendix B L2127–2156 | partly: only `console.write`, `process.arguments.*`, `configuration.read` are host-defined; `panic`, `diverge` built in | Koka, original | S | **Simplify** to the host effects that exist plus a naming convention; drop memory, gpu, task, channel, unsafe, ffi entries. | [ ] cut  [ ] keep  [ ] defer |
| EFF-17 | Effect aliases grouping domain effects | L1842; L2129 | spec only | Koka aliases | S | **Defer** until signatures get long in real programs. | [ ] cut  [ ] keep  [ ] defer |
| EFF-18 | Observability as an effect; pure code cannot log | Logging, Metrics, and Tracing L1690–1692 | spec only (falls out of EFF-1) | Koka | S | **Keep** as a principle; no new mechanism needed. | [ ] cut  [ ] keep  [ ] defer |
| EFF-19 | Package capability policy `allow`/`deny` in manifest | L1190–1194; L1700 | spec only | Deno permissions | M | **Defer** to packaging. | [ ] cut  [ ] keep  [ ] defer |

## 5. Contracts, refinements and verification

| ID | Feature | Spec location | Status | From | Cost | Recommendation | Decision |
| --- | --- | --- | --- | --- | --- | --- | --- |
| CON-1 | `requires` / `ensures` with `result`, checked at run time | Preconditions and Postconditions L891–926 | implemented (both back ends) | Eiffel, Dafny | M; writing predicates | **Keep:** the thesis. | [ ] cut  [ ] keep  [ ] defer |
| CON-2 | `old(expr)` entry snapshots in postconditions | L910, L920 | implemented | Eiffel, Dafny | S | **Keep.** | [ ] cut  [ ] keep  [ ] defer |
| CON-3 | Contract purity firewall: only finalized-pure calls, no mutation or control transfer | L914–918 | implemented | Dafny functions, SPARK | M | **Keep:** a predicate with effects is not a contract. | [ ] cut  [ ] keep  [ ] defer |
| CON-4 | Frame inference plus `preserves` clauses | L910; L1948 | spec only | Dafny `modifies`, SPARK `Global` | L | **Cut:** under value semantics the frame is exactly the `inout` parameters and the effect row. | [ ] cut  [ ] keep  [ ] defer |
| CON-5 | CHECK / IGNORE contract policies | L924; L1293 | implemented (IGNORE only through the C library) | Eiffel assertion levels | S | **Simplify:** always CHECK until a measured need appears, so "runtime-checked" always means checked. | [ ] cut  [ ] keep  [ ] defer |
| CON-6 | Deterministic obligation templates table | L922, L926 | implemented (internal) | original | M | **Keep** internally; it is the hook for evidence status. | [ ] cut  [ ] keep  [ ] defer |
| CON-7 | Loop `invariant { … }` | Invariants and Loops L928–946 | partly: parsed, typed, never checked | Dafny | S; annotation | **Keep** and check at run time (ROADMAP C2); an accepted unchecked clause is a false claim. | [ ] cut  [ ] keep  [ ] defer |
| CON-8 | Loop `decreases { … }` measure | L930–946 | partly: required on repeating loops, never checked | Dafny | S; annotation on every loop | **Keep** and check at run time; add `for x in xs` so most loops need none. | [ ] cut  [ ] keep  [ ] defer |
| CON-9 | Ghost declarations, `lemma`, `Proof<…>` | Ghost State and Erasure L948–962 | spec only | Dafny, F* | L | **Cut:** no prover. | [ ] cut  [ ] keep  [ ] defer |
| CON-10 | Proof modes `check` / `verify` / verified profile / `audit` | Proof Modes L964–977 | spec only | SPARK levels | L | **Cut:** one mode (check at run time) exists and is planned. | [ ] cut  [ ] keep  [ ] defer |
| CON-11 | Evidence labels Declared / Runtime-checked / Proved / Unknown | L979–988 | spec only (planned, ROADMAP C2) | original | S | **Keep:** this is "contracts are trustworthy" made visible. | [ ] cut  [ ] keep  [ ] defer |
| CON-12 | Recoverable validation `validate EmailAddress(input)` and safe base projection | Runtime Contract Fallback L990–1000 | spec only (planned in data layer) | original | S | **Keep**, redesigned as a validating constructor that `fails<E>`. | [ ] cut  [ ] keep  [ ] defer |
| CON-13 | `unsafe assume_refined(x)` | L992–998 | spec only | original | S | **Cut:** an unchecked refinement makes every refinement untrustworthy. | [ ] cut  [ ] keep  [ ] defer |
| CON-14 | Authored Boolean tests `test "label" { expr }`, `sol test` | Specifications and Generated Tests L1004–1014 | implemented | Zig, D | S | **Keep.** | [ ] cut  [ ] keep  [ ] defer |
| CON-15 | `spec f { example … property … for all … }` blocks | L1016–1032; grammar L2063 | spec only | QuickCheck, Pyret | M; new block form | **Simplify:** drop the `spec` block; generate tests from `requires`/`ensures` (ROADMAP C2) and keep `test` for examples. | [ ] cut  [ ] keep  [ ] defer |
| CON-16 | Boundary generation from refinements, mutation operators, shrinking, seeds | L1016 | spec only | QuickCheck, Hypothesis | M | **Defer** into C2's contract-driven testing. | [ ] cut  [ ] keep  [ ] defer |
| CON-17 | Proof caches keyed on semantics | L887; L1840 | spec only | Dafny, F* | M | **Cut:** nothing to cache. | [ ] cut  [ ] keep  [ ] defer |
| CON-18 | SMT discipline (theories, triggers, budgets) and verification engine | Solver Discipline L1034–1043; Verification Engine L1575–1579 | spec only | Dafny, F* | L | **Defer:** keep one paragraph saying proof may come later; remove the design. | [ ] cut  [ ] keep  [ ] defer |
| CON-19 | Symbolic execution, abstract interpretation, bounded protocol model checking as discharge methods | L885 | spec only | common | L | **Cut.** | [ ] cut  [ ] keep  [ ] defer |
| CON-20 | Cost contracts `cost { time <= logarithmic(n) allocation == 0 B }` | Cost and Resource Contracts L1045–1056; grammar L2068 | spec only | original (resource-aware ML) | L; unverifiable | **Cut:** cannot be checked at run time or by testing, so it is never trustworthy. | [ ] cut  [ ] keep  [ ] defer |
| CON-21 | Atomicity verification, named invariants, separation logic | L1170–1172 | spec only | Iris, Pulse | L | **Cut.** | [ ] cut  [ ] keep  [ ] defer |
| CON-22 | Predicate assumptions, refinement-aware exhaustiveness, static discharge of refinements | L517 | spec only | Liquid Haskell | L | **Cut:** requires a prover. | [ ] cut  [ ] keep  [ ] defer |

## 6. Concurrency, protocols and distributed systems

| ID | Feature | Spec location | Status | From | Cost | Recommendation | Decision |
| --- | --- | --- | --- | --- | --- | --- | --- |
| CONC-1 | Structured concurrency `concurrent cancel_on_error { … }`, policies `collect_all`, `supervise` | Structured Concurrency L1060–1094 | spec only | Trio, Swift | L | **Defer:** host-driven async may matter for Wasm someday; not for the thesis. | [ ] cut  [ ] keep  [ ] defer |
| CONC-2 | `task.spawn`/`task.suspend` effects; suspension as effect vs computation kind | L874; open question 2 L1862 | spec only | Koka, Kotlin | M | **Defer** with CONC-1. | [ ] cut  [ ] keep  [ ] defer |
| CONC-3 | Race safety by ownership; lock order and cycle checking | Race Safety L1096–1098 | spec only | Rust, Pony | L | **Cut:** immutable values have no races. | [ ] cut  [ ] keep  [ ] defer |
| CONC-4 | Actors with typed handlers and mailbox capacity/overflow in the type | Actors and Channels L1100–1112 | spec only | Erlang, Pony, Swift | L | **Cut.** | [ ] cut  [ ] keep  [ ] defer |
| CONC-5 | Channels as linear endpoints with protocol states | L1102; `channel.send` L874 | spec only | session types, Go | L | **Cut.** | [ ] cut  [ ] keep  [ ] defer |
| CONC-6 | Protocol types / typestate `protocol Connection { state …  transition … }` | Protocol Types and State Machines L1114–1131; L2005–2025 | spec only | typestate (Plaid), Idris | L; linear handles | **Cut:** needs linear resources; an enum state plus `requires` states the same rule as a contract. | [ ] cut  [ ] keep  [ ] defer |
| CONC-7 | `transaction` declarations with `isolation =`, `retry =` | Transactions L1133–1152; L328; grammar L2062 | spec only | SQL, original | L | **Cut:** transactions belong to a database capability, not the language. | [ ] cut  [ ] keep  [ ] defer |
| CONC-8 | Commit-coupled outbox events | L1152; L1965 | spec only | outbox pattern | M | **Cut.** | [ ] cut  [ ] keep  [ ] defer |
| CONC-9 | Durable workflows and sagas `workflow`, `step … retry … compensate` | Durable Workflows and Sagas L1154–1168; grammar L2062 | spec only | Temporal | L | **Cut:** a framework, not a language feature. | [ ] cut  [ ] keep  [ ] defer |
| CONC-10 | Supervision and supervised actor restart | L841, L1092, L1356 | spec only | Erlang | L | **Cut.** | [ ] cut  [ ] keep  [ ] defer |

## 7. Modules, packages, identity and compatibility

| ID | Feature | Spec location | Status | From | Cost | Recommendation | Decision |
| --- | --- | --- | --- | --- | --- | --- | --- |
| MOD-1 | `module` declaration, multi-file modules, `use module.path.Symbol`, directory packages | Modules and Visibility L439–445 | implemented | common | M | **Keep.** | [ ] cut  [ ] keep  [ ] defer |
| MOD-2 | Visibility private / module / package / public | L441 | partly: `public` and `private` only | Rust, Swift | S | **Simplify** to public and private. | [ ] cut  [ ] keep  [ ] defer |
| MOD-3 | Grouped, wildcard, relative imports; aliases; re-exports | L313, L443, L445 | spec only | Rust | M | **Simplify:** grouped imports only; cut wildcards, relative paths, aliases, re-exports. | [ ] cut  [ ] keep  [ ] defer |
| MOD-4 | No friend access; cross-package internal access needs a capability | L441 | spec only | original | M | **Cut** the capability part: visibility is not authority. | [ ] cut  [ ] keep  [ ] defer |
| MOD-5 | Package manifest with targets, profiles, dependencies, lockfiles | Packages and Editions L1178–1196 | spec only | Cargo | M | **Simplify** to path dependencies (ROADMAP step 9); drop `targets` and `profile`. | [ ] cut  [ ] keep  [ ] defer |
| MOD-6 | Stable semantic IDs; `@stable("…")` evolution token | Stable Semantic Identities L1198–1209 | implemented (package-local, top-level, public only) | Unison (identity), original | M | **Keep:** patches, diffs and merges hang on it. | [ ] cut  [ ] keep  [ ] defer |
| MOD-7 | Dependency-qualified IDs; IDs across forks, vendoring, generated code | L1207; open question 6 L1866 | spec only | Unison | M | **Defer** to packaging. | [ ] cut  [ ] keep  [ ] defer |
| MOD-8 | Public API fingerprint and change classes (source, binary, wire, behavior-strengthening/weakening, breaking) | API Compatibility L1320–1322 | partly: `sol diff` reports signature, effect, capability and contract changes | Elm, cargo-semver-checks | M | **Simplify** to the contract and signature delta `sol diff` gives; drop binary, wire and layout classes. | [ ] cut  [ ] keep  [ ] defer |
| MOD-9 | Versioned schemas `record … version 3 compatible backward`, `@field(n)`, `migrate` | Schema Definitions and Evolution L1301–1318; grammar L2080 | spec only | Protocol Buffers, Avro | L | **Defer:** real but separate; not needed to test the thesis. | [ ] cut  [ ] keep  [ ] defer |
| MOD-10 | Registry and supply chain: signed, content-addressed, policy gates | Package Registry and Supply Chain L1694–1702 | spec only | Cargo, npm, Sigstore | L | **Defer.** | [ ] cut  [ ] keep  [ ] defer |
| MOD-11 | Reproducible builds; build scripts as sandboxed Wasm components | Build Reproducibility L1645–1647 | spec only | Nix, Bazel | L | **Defer** reproducible builds; **cut** build scripts. | [ ] cut  [ ] keep  [ ] defer |
| MOD-12 | Typed derives, procedural derives, semantic transforms | Key Decisions L203; L1702 | spec only | Rust `derive` | L | **Cut:** structural equality and copy already cover what derives usually produce. | [ ] cut  [ ] keep  [ ] defer |

## 8. Runtime, hosting, interop and back ends

| ID | Feature | Spec location | Status | From | Cost | Recommendation | Decision |
| --- | --- | --- | --- | --- | --- | --- | --- |
| RT-1 | `@entry` application entry point: capability parameters, `()` or `Int64` result to exit status | Application Entrypoint L1211–1230 | implemented | original | S | **Keep:** authority enters only here. | [ ] cut  [ ] keep  [ ] defer |
| RT-2 | Trusted host profile: `Console.write`, `Arguments`, `Configuration`, exact grants | Trusted Interpreter Host Profile L1232–1246 | implemented | object capabilities | M | **Keep.** | [ ] cut  [ ] keep  [ ] defer |
| RT-3 | `sol run` with `--config`, arguments after `--`, and `--i64` scalar mode | Interpreter Application Command L1248–1271 | implemented | original | S | **Simplify:** drop `--i64` scalar mode; arguments already supply inputs. | [ ] cut  [ ] keep  [ ] defer |
| RT-4 | Typed owning IR, compilation-session C API, resource limits, hardened file loading | Canonical Typed Interpreter IR L1273–1289 | implemented (internal) | original | L | **Keep** the code, **move** the text to compiler documentation; it is not language. | [ ] cut  [ ] keep  [ ] defer |
| RT-5 | Reference interpreter with bounded steps, depth, values, text, host calls | L1291–1299 | implemented | original | L | **Keep:** it defines the semantics. | [ ] cut  [ ] keep  [ ] defer |
| RT-6 | Core Wasm backend via Binaryen; every value one `i64`; host capabilities as imports | WebAssembly Components L1343–1345; L1769–1771; L1593 | implemented | original | L | **Keep.** | [ ] cut  [ ] keep  [ ] defer |
| RT-7 | Wasm Component Model: interfaces, resources, worlds, `component` library layer | L1343–1345, L1357, L1677 | spec only | WebAssembly Component Model | L | **Defer:** the natural host boundary later, not now. | [ ] cut  [ ] keep  [ ] defer |
| RT-8 | C FFI `extern "C"` with `ffi { ownership … nullability … thread … }`, `foreign_slice` | Foreign Function Interface L1324–1341; L2154 | spec only | Rust, Zig | L | **Cut:** host imports declared as capabilities are the FFI. | [ ] cut  [ ] keep  [ ] defer |
| RT-9 | Runtime profiles: native static, native hosted, embedded, Sol VM | Runtime Profiles L1347–1361 | spec only | Rust | L | **Cut:** one target. | [ ] cut  [ ] keep  [ ] defer |
| RT-10 | `@repr(C)`, `@repr(transparent)`, stable native ABI and ABI manifests | ABI and Layout L1363–1367; open question 5 L1865 | spec only | Rust | M | **Cut;** keep only stable Wasm export names (ROADMAP step 9). | [ ] cut  [ ] keep  [ ] defer |
| RT-11 | LLVM, Cranelift, C back ends; Sol VM; MLIR-style multilevel lowering | Backends L1587–1599; L1585 | spec only | Rust, MLIR | L | **Cut:** no native backend is planned. | [ ] cut  [ ] keep  [ ] defer |
| RT-12 | Sol IR plus SSA MIR with explicit drops, regions, layout | Sol IR and MIR L1581–1585; L1530 | spec only (MIR was removed) | Rust MIR | L | **Cut;** ROADMAP step 6 already says a lean IR comes later if needed. | [ ] cut  [ ] keep  [ ] defer |
| RT-13 | Incremental compilation with semantic cache keys; incremental parsing | Incremental Compilation L1603–1605; L1567 | spec only | rust-analyzer, Salsa | L | **Defer.** | [ ] cut  [ ] keep  [ ] defer |
| RT-14 | Opt-in runtime reflection | Reflection and Serialization Safety L1722–1724; L1356 | spec only | Java, Go | L | **Cut:** reflection weakens what a signature promises. | [ ] cut  [ ] keep  [ ] defer |
| RT-15 | Deserialization as a validation boundary; no arbitrary object graphs | L1722–1724 | spec only | common | M | **Defer:** the refined-type validating constructor is the mechanism when it comes. | [ ] cut  [ ] keep  [ ] defer |
| RT-16 | Panic policy: abort, terminate task, restart actor, or trap | L841 | partly: interpreter reports, Wasm reports through globals then traps | Rust `panic=abort` | S | **Simplify** to one behavior: report and stop. | [ ] cut  [ ] keep  [ ] defer |

## 9. AI-native workflow and semantic editing

| ID | Feature | Spec location | Status | From | Cost | Recommendation | Decision |
| --- | --- | --- | --- | --- | --- | --- | --- |
| AI-1 | Intent blocks `intent transfer { purpose: … preserve: … forbid: … }` | Intent Blocks L1379–1396; L1919; grammar L2063 | spec only | original | M; prose to maintain | **Cut:** prose fields are unchecked claims; the enforceable parts are already `requires`/`ensures`. | [ ] cut  [ ] keep  [ ] defer |
| AI-2 | Semantic patch DSL `patch f { add parameter … preserve { … } }`; JSON patch envelope | Semantic Patch Language L1398–1419; L2027–2046; Appendix C.2 L2193–2212 | partly: `sol patch` exists with whole-declaration replacement and fingerprints, not this DSL | Coccinelle | L | **Simplify** to what `sol patch` does; cut the DSL and its prose `preserve`. | [ ] cut  [ ] keep  [ ] defer |
| AI-3 | Structured diagnostics: stable codes, spans, subjects, repair candidates | Machine-Readable Diagnostics L1421–1442; Appendix C.1 L2158–2191 | partly: codes, spans, human/JSON output; no subject IDs or repairs | Rust, TypeScript | M | **Keep** codes and JSON; **defer** repair candidates. | [ ] cut  [ ] keep  [ ] defer |
| AI-4 | `sol check-change` behavior-change report | Change-Oriented Compilation L1444–1464 | partly: `sol diff` | original | M | **Simplify** to `sol diff`; drop cost and proof lines. | [ ] cut  [ ] keep  [ ] defer |
| AI-5 | Context bundles / packets (callers, callees, authority, omissions) | Context Bundles L1466–1482; L1807 | spec only (`sol contracts` covers part) | original | M | **Simplify** to `sol contracts` for one declaration and what it depends on (ROADMAP C1). | [ ] cut  [ ] keep  [ ] defer |
| AI-6 | Change-evidence envelopes, verified-edit records, attestations | Change-Evidence Records L1484–1498 | spec only | SLSA, in-toto | L | **Cut:** process infrastructure, not language. | [ ] cut  [ ] keep  [ ] defer |
| AI-7 | Trust and approval policy gates (new capabilities, weakened contracts) | Trust and Approval Model L1500–1502; L1717 | spec only | original | M | **Defer:** a CI check over `sol diff` output when wanted. | [ ] cut  [ ] keep  [ ] defer |
| AI-8 | Full public serialized semantic IR / semantic graph as artifact | Canonical Intermediate Representation L1504–1524; L179, L296 | spec only | Unison, MLIR | L | **Cut:** `sol contracts` is the compact projection the thesis needs; a full IR is twenty times larger (ROADMAP C1). | [ ] cut  [ ] keep  [ ] defer |
| AI-9 | `sol inspect` versioned syntax/HIR/types/effects/contracts projections | L1633 | implemented | original | M | **Simplify:** keep as a debugging aid; stop versioning it as an interface. | [ ] cut  [ ] keep  [ ] defer |
| AI-10 | `sol effects` call-site and row report | L1627 | implemented | original | S | **Simplify:** fold into `sol contracts` (effects are already in signatures). | [ ] cut  [ ] keep  [ ] defer |
| AI-11 | `sol contracts`, `sol diff`, `sol show`, `sol patch`, `sol merge`, `sol merge-file` | Contract Tools L1773–1775 | implemented | original | M | **Keep:** this is the product. | [ ] cut  [ ] keep  [ ] defer |
| AI-12 | Maintenance experiment / Minimum Viable Sol / comparative study plan | L185; Minimum Viable Sol L1798–1829 | spec only | original | — | **Cut** from the specification; ROADMAP C5 owns it. | [ ] cut  [ ] keep  [ ] defer |

## 10. Toolchain and standard library

| ID | Feature | Spec location | Status | From | Cost | Recommendation | Decision |
| --- | --- | --- | --- | --- | --- | --- | --- |
| TOOL-1 | Target CLI: `sol new`, `sol verify --profile`, `sol build --target native`, `sol explain`, `sol audit` | Command-Line Tool L1607–1625 | spec only for these | Cargo | M | **Cut** `verify`, `audit`, native targets; **defer** `new`, `explain`. | [ ] cut  [ ] keep  [ ] defer |
| TOOL-2 | `sol test` JSON results, `sol build`, `sol run --wasm`, `-O` | L1014; L1629 | implemented | common | M | **Keep.** | [ ] cut  [ ] keep  [ ] defer |
| TOOL-3 | Language server features (effects in completion, counterexamples, ownership views) | Language Server and IDE L1635–1643 | spec only | common | L | **Defer.** | [ ] cut  [ ] keep  [ ] defer |
| TOOL-4 | Generated API documentation from signatures and contracts | Documentation L1657–1659 | spec only | rustdoc | M | **Simplify:** `sol contracts` with doc comments is the documentation. | [ ] cut  [ ] keep  [ ] defer |
| LIB-1 | Library layers `core` / `alloc` / `std` / `verify` / `component` / `embedded` | Library Layers L1667–1680 | spec only | Rust | L | **Simplify** to one prelude written in Sol over intrinsics, plus host capability modules; cut `alloc`, `verify`, `embedded`. | [ ] cut  [ ] keep  [ ] defer |
| LIB-2 | Small freestanding core; hosted functions in capability packages; no hidden clock/locale/env | Standard Library Principles L1663–1665 | spec only (follows from EFF-4) | original | S | **Keep** as principle. | [ ] cut  [ ] keep  [ ] defer |
| LIB-3 | Time (monotonic, civil, instant, zones) and randomness (pseudo vs secure) distinctions | Text, Time, and Randomness L1682–1684 | spec only | common | M | **Defer.** | [ ] cut  [ ] keep  [ ] defer |
| LIB-4 | Async, cancellation-aware networking; DNS/TLS/credentials as capabilities | Networking and Services L1686–1688 | spec only | common | L | **Defer.** | [ ] cut  [ ] keep  [ ] defer |
| LIB-5 | Security model and threat table | Security Model L1704–1720 | narrative | common | — | **Simplify:** keep the capability and contract rows; remove memory-corruption, supply-chain and DoS rows that depend on cut features. | [ ] cut  [ ] keep  [ ] defer |

## Overlaps

| Group | Features | Keep |
| --- | --- | --- |
| Abstraction over providers | Capabilities (EFF-5), capability wrappers (EFF-8), planned capability interfaces (ROADMAP step 8), traits (TYP-17), trait objects (TYP-20) | Capabilities with interfaces for anything with authority; traits only for operations on data. Cut trait objects. |
| Substituting behavior in tests | Exact handlers (EFF-9), general handlers (EFF-10), capability wrappers (EFF-8), passing a different capability | Passing a different capability that implements the same interface. Cut both handler forms. |
| Domain identity | Distinct types (TYP-12), refined types (TYP-13), currency/unit types (TYP-30, TYP-31) | One form: `type UserId = refined Int64` with an optional `where`; a distinct type is a refined type without a predicate. |
| Where a predicate lives | Refined types (TYP-13), inline parameter/field refinements (TYP-15), `requires` (CON-1), `using` predicates (TYP-14) | Refined types for facts about a type, `requires` for facts about a call. |
| Scoping | Regions (OWN-15), lexical blocks, `using` (SYN-15), `modify` scopes (OWN-13) | Ordinary blocks. |
| Mutation | `var` and field assignment (OWN-12, OWN-14), `inout` (OWN-6), `modify` (OWN-13), uninitialized `var` (OWN-11), record update `with` (SYN-18) | `var`, `inout`, and `with`. |
| Parameter modes | By value, `borrow` (OWN-5), `inout` (OWN-6), `Owned` (OWN-7), `shared` (OWN-8), `handle` (OWN-9) | By value, `borrow`, `inout`. |
| Defensive stops | `panic` (EFF-11), `require … else` (EFF-13), `unreachable because` (EFF-14), refined construction failure, contract failure, `fail` (failure.md) | `panic`, `require … else`, `fail`; `unreachable` without `because`. |
| Sequences | `Array` (TYP-22), `Vector` (TYP-23), `List` (TYP-24), `View` (TYP-26), `Slice` (TYP-27), `Stream` (TYP-28) | `List`. |
| Product types | Records (TYP-1), tuples (TYP-4) | Records in public signatures; tuples locally. |
| Call-order rules | Protocol typestate (CONC-6), enum state plus `requires` | Enum state plus `requires`. |
| Examples and properties | `test` (CON-14), `spec` examples and properties (CON-15), generated tests from contracts (ROADMAP C2) | `test` plus contract-driven generation. |
| Stating intent | Intent blocks (AI-1), contracts, doc comments, patch `preserve` prose (AI-2) | Contracts, with doc comments for prose. |
| Projections for tools | `sol inspect` (AI-9), `sol effects` (AI-10), `sol contracts` (AI-11), context bundles (AI-5), public semantic IR (AI-8) | `sol contracts`. |
| Change reports | `sol check-change` (AI-4), API compatibility classes (MOD-8), `sol diff` | `sol diff`. |
| Resource claims | Cost contracts (CON-20), `resources {}` (OWN-22), runtime profiles (OWN-21), allocator capability (OWN-23) | None. |
| Assurance levels | CHECK/IGNORE (CON-5), proof modes (CON-10), evidence labels (CON-11) | Evidence labels, with CHECK always on. |
| Identity | `@stable` tokens (MOD-6), schema `@field(n)` (MOD-9), semantic IR stable IDs (AI-8) | `@stable`. |
| Effect abstraction | Capability-parameterized atoms (EFF-4), row parameter `effects E` (EFF-3), effect aliases (EFF-17) | Atoms plus the single row parameter. |

## Borrowed without adaptation

| Feature | From | Why it exists there | Why that does not hold in Sol |
| --- | --- | --- | --- |
| Affine-by-default values, moves, deterministic destruction (OWN-1, OWN-2) | Rust | Frees memory without a GC and prevents use-after-free of owned buffers | Aggregates are immutable heap objects owned by the runtime; a copy is as safe as a move, and the compiler already treats data as copyable. |
| `Copy` trait (OWN-26) | Rust | Opt-in to bitwise copy of types without destructors | No destructors; copyability is structural. |
| Lifetimes, `View`, `Slice`, borrow regions (OWN-3, OWN-4, TYP-26, TYP-27) | Rust | Relate references to the data they point into | There are no reference values. |
| `Drop` / `close` (OWN-16) | Rust | Release memory and OS resources at a known point | No user-visible memory; host resources are capabilities. |
| Interior mutability cells (OWN-17) | Rust | Mutate through a shared reference | No shared references. |
| `Send` / `Share` (OWN-18) | Rust | Prove a type is safe to move or share across threads | Immutable values are always safe to share; no threads are planned. |
| `unsafe`, raw pointers, `from_raw_parts` (OWN-19, OWN-20) | Rust | Escape the borrow checker for FFI and performance | Wasm linear memory is sandboxed; the only boundary is a host import. |
| `dynamic Trait` objects (TYP-20) | Rust | Runtime polymorphism with a vtable ABI | Monomorphization plus function values; no native ABI to keep stable. |
| Allocators, regions, arenas, `memory.pin` (OWN-15, OWN-23, OWN-24) | Zig, Rust, Cyclone | Control where and when memory is allocated | The runtime owns memory (bump-allocated, reset per entry). |
| Real-time, heap-free profiles, `resources {}`, cost contracts (OWN-21, OWN-22, CON-20) | SPARK, embedded Rust | Certify embedded timing and memory | Embedded is not a target, and every aggregate allocates. |
| `IntSize`/`UIntSize`, `Int128`, integer zoo (TYP-5) | Rust | Pointer arithmetic and hardware widths | No pointers; one `i64` slot per value. |
| `@repr`, native ABI, LLVM/Cranelift/C back ends, MIR (RT-10 to RT-12) | Rust | Native code and C interop | WebAssembly is the only target. |
| Editions (SYN-6) | Rust | Evolve syntax without breaking a large crate ecosystem | No ecosystem; pre-1.0 changes are allowed (L280). |
| Associated types, HKT, const generics (TYP-19, TYP-21) | Rust, Haskell | Expressive generic libraries | The Sol library is List, Map and Text; contracts do not get shorter. |
| General algebraic handlers (EFF-10) | Koka | Define control abstractions (async, generators, exceptions) as libraries | Sol's stated use is test substitution, which capabilities already provide. |
| Ghost state, lemmas, proof modes, SMT (CON-9, CON-10, CON-18) | Dafny, F* | Static proof | No prover in the near term. |
| Protocol typestate, linear channels (CONC-5, CONC-6) | Idris, session types | Enforce call order on linear resources | No linear values under value semantics. |
| Actors, mailboxes, supervision (CONC-4, CONC-10) | Erlang, Pony | Isolate mutable state across threads | No shared mutable state, no threads. |
| Extension methods, overloading (SYN-11, SYN-12) | C#, Kotlin | Add methods to types you do not own | Free functions are equivalent and keep one name per declaration. |

## Missing

- **Value semantics as a stated rule.** The specification still says values are affine (L618) and memory is affine ownership with regions (L197); the decided model (data copies, aggregates immutable, only `borrow`/`inout`) is written nowhere.
- **Iteration over collections.** There is no `for x in xs` in the specification; without it every loop needs a hand-written `decreases`.
- **Quantifiers and aggregates in contracts** (`all x in xs: …`, sums, counts). The only sketch is `values[0..index].sum()` (L940); ROADMAP C4 needs a design.
- **Contracts on interfaces.** Trait and capability members cannot carry `requires`/`ensures` (L553, L2125), so an abstraction has no contract to work from.
- **Capability interfaces** (ROADMAP step 8) are not in the specification.
- **Function values and closures:** capture semantics and multi-use rules are unspecified (they are move-only today, L1736).
- **Text operations** needed for real programs (concatenation, length, conversion) are unspecified.
- **Evidence status per clause** (CON-11) is listed as vocabulary but not tied to the contract view or to what each clause kind's "checked" means.
- **Memory reclamation for Wasm** beyond reset-per-entry; L304 forbids depending on tracing collection, which rules out Wasm GC without saying what replaces it.
