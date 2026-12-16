# Design: lambdas (anonymous functions with captured values)

Status: approved by the owner on 2026-12-14, all five recommendations in §3,
and implemented. The specification's @lambdas and @recursion sections are the
normative text; this document keeps the reasoning. Codes changed from the
draft: lambda syntax errors are `BONE-PARSE-033` (032 was taken by `var`
patterns), capability capture is `BONE-TYPE-042` (041 is a bytes literal
element), passing a captured name as `inout` is `BONE-OWNERSHIP-004` (as for
`.value`), and capturing a local an `inout` argument of the same call holds is
`BONE-OWNERSHIP-003`. Superseded in part on 2026-12-15: a lambda no longer
belongs to the function that contains it in the recursion check, but is a node
of the call graph of its own (specification, Recursion).

## 1. Summary

- A lambda is an expression, `function(x: Int64) -> Int64 { x + offset }`. It
  has the same syntax as a function declaration, without the name and without
  contract clauses.
- It captures the names it uses from the enclosing body *by value, at
  creation*. Captured names are read-only inside the lambda. A `var` or an
  `inout` parameter is captured as a snapshot. Capabilities cannot be captured,
  so a lambda is always data, like a named function value.
- Its effect row is inferred from its body, as a private function's is. It may
  also be written. Its type is an ordinary function type, so it works wherever
  a function value already does: parameters, record fields, `let`, and the
  effect-row parameter `<effects E>`.
- The recursion rule changes in two ways, so that lambdas do not make every
  higher-order function recursive. A lambda belongs to the function that
  contains it. A call through an *open* callback (one whose row is the
  caller's own `E`) adds no edge to the call graph.
- The prelude gains `map`, `filter`, `fold` and `sort_by`, written in Bone.
  Function types are still not type arguments, so there is no list of closures.

**What self-hosting and real tools need from this.** A compiler can be written
without lambdas, using enums, `match` and `for`. Ordering, however, comes up
everywhere: sorting diagnostics by location, declarations by name, and
instances deterministically. Today each order needs its own hand-written sort.
`sort_by` with a comparator, together with `map`, `filter` and `fold`, removes
most of that boilerplate from the Bone front end and from tools such as a
formatter, a linter or a `grep`-like search. The self-hosted compiler must also
*implement* lambdas, including in its own Wasm back end. That is the main
argument for keeping the feature small: explicit types, no capability capture,
and no new Wasm machinery.

## 2. Proposed specification text

The text below is written to be pasted into `docs/specification.typ`. It adds a
new section after @callbacks and makes the edits listed after it.

````typst
== Lambdas <lambdas>

A _lambda_ is an expression whose value is a function. It is written like a function declaration without a name, type parameters or contract clauses: a parameter list with types and modes, a result type, an optional `effects` clause, and a body.

#listing([Lambdas passed to the prelude's list functions, and one stored in a record.], ```bone
module lambdas

record Scaler {
    apply: function(Int64) -> Int64 effects { pure },
}

function scaled(values: List<Int64>, factor: Int64) -> List<Int64> effects { pure } {
    return map(values, function(value: Int64) -> Int64 { value * factor })
}

function scaler(factor: Int64) -> Scaler effects { pure } {
    return Scaler { apply = function(value: Int64) -> Int64 { value * factor } }
}

test "lambdas capture values" {
    var factor = 3
    let triple = scaler(factor)
    factor = 10
    let positives = filter([3, -1, 4], function(x: Int64) -> Bool { x > 0 })
    let by_length = sort_by(["ccc", "a", "bb"], function(a: Text, b: Text) -> Bool {
        length(a) < length(b)
    })
    let captured = triple.apply(2) == 6 && scaled([1, 2], factor) == [10, 20]
    captured && positives == [3, 4] && by_length == ["a", "bb", "ccc"]
}
```)

*Syntax.* `function` followed by `(` where an expression is expected begins a lambda. Every parameter has a type, and the result type is required. `effects { … }` may follow the result type. A lambda has no name, and `function name(` inside a body is `BONE-PARSE-033`. A lambda has no `authority`, `requires`, `ensures`, `fails` or `decreases` clause (`BONE-PARSE-033`); a function that needs a contract is declared with a name. Parameter modes are those of a function type: by value, `borrow` and `inout`.

*Type.* The type of a lambda is `function(P1, …) -> R effects { row }`, with the parameter types and modes and the result type written in the lambda, and its row (below). A lambda is accepted wherever a value of a function type is expected, under the rule for function values: its row MUST be contained in the expected row, unless the expected row is an effect-row parameter, which the lambda's row then determines (@callbacks). Parameter types, modes and result type MUST match the expected type exactly.

*Body.* The body is a function body. `return` ends the lambda, not the function around it. `break` and `continue` cannot leave the lambda. `try` and `fail` make the lambda fail, as they would a function (Chapter 7). `old` and `result` are not available in a lambda, even when the lambda is written in an `ensures` clause (`BONE-CONTRACT-003`).

*Capture.* A lambda may use the parameters and locals of the bodies that enclose it: the function's, an enclosing lambda's, loop variables and `match` bindings. Each such name is _captured_.

- The value of a captured name is copied when the lambda expression is evaluated. Later changes to a `var` or an `inout` parameter that was captured do not reach the lambda, and the lambda cannot change it. Capture is the same as `let copy = name` written just before the lambda.
- A captured name is immutable inside the lambda. Assigning to it is `BONE-TYPE-025`, and passing it as an `inout` argument is `BONE-OWNERSHIP-004`.
- A name that is a capability, a bound capability operation, or a value that holds one, cannot be captured (`BONE-TYPE-042`). A lambda's parameters and result cannot be or hold a capability either (`BONE-TYPE-042`). A lambda therefore performs no capability effects, and its row holds only `panic`, `diverge`, `fails<E>` and the effect-row parameter of the function around it.
- A loop variable is a fresh binding in each iteration, so a lambda created in a `for` loop captures that iteration's value.
- A lambda inside a generic function may use its type parameters. A lambda has no type parameters of its own.

*Effects.* A lambda without an `effects` clause has its row inferred from its body, as a private function does (@rows). A lambda with an `effects` clause has exactly that row, and its body MUST stay within it (`BONE-EFFECT-002`). Evaluating a lambda expression has no effect. Only calling it does.

*Values.* A lambda value is a function value (@value-semantics): data that can be copied, stored in a record or tuple field, passed and returned, and called any number of times. It has no equality, and it is not a type argument (@generics), so it cannot be an element of a list or a map. Two evaluations of one lambda expression give two values with no identity to tell them apart.

*Contracts.* A lambda may be written in a predicate (@purity). Creating it is pure, and a call that receives it is charged the lambda's row, as with any function value. So `ensures { sort_by(result, function(a: Int64, b: Int64) -> Bool { a < b }) == result }` is allowed, because `sort_by` with that lambda has the empty row.

*Execution.* Evaluating a lambda copies its captured values in the order they first occur in its body. In the interpreter this counts one value and one step for each captured name, as building a tuple does (@data-gaps). Calling a lambda is a call. It counts toward the call depth and is charged like a call of a named function. Both back ends behave identically (@wasm).

#status-table((
  ([Lambda expressions; capture by value; inferred or written rows], [Implemented]),
  ([Capturing capabilities], [Not supported (@not-part)]),
))
````

**Edits elsewhere in the specification.**

- **@value-semantics, "Function values are data":** change "a named function, a
  function-typed parameter or field" to "a named function, a lambda (@lambdas),
  a function-typed parameter or field".
- **@callbacks, last paragraph:** add "A lambda cannot capture a capability, so
  it cannot use one either (@lambdas)."
- **@recursion:** replace the last two bullets of the edge list and add two
  paragraphs:

```typst
- naming a function as a value;
- a call through a function value whose type's row is the effect-row parameter of the function making the call (an _open callback_): no edge, but see below;
- any other call through a function value: every function the program names as a value, and every function that contains a lambda.

*Lambdas.* A lambda belongs to the function whose body contains it. The calls a lambda makes, the functions it names and the lambdas inside it are edges of that function, and a lambda is never itself on a cycle. A call made from a lambda's body is measured as a call from that function, with the measure the function had when it evaluated the lambda expression. The lambda carries that measure with its captured values. So a measured function that passes a lambda calling itself to `map` needs no other measure.

*Open callbacks.* An open callback can only hold a value that the caller passed in, or a lambda the function created itself. So the edge for calling it is placed where the value is chosen. A function that passes, for a parameter whose type's row is the callee's effect-row parameter, a value that is not the name of a function, a lambda, a `let` bound to one of those, or an open callback of its own, gets the edges of a call through a function value. Higher-order functions written with `<effects E>` are therefore not recursive merely because the callbacks given to them call them again.
```

- **Later table:** delete the row "Lambda expressions".
- **@not-part:** change "Callbacks that use capabilities, and closures (deferred
  past v0.1)" to "Callbacks and lambdas that use capabilities". The reason stays
  as it is, minus the clause about closures.
- **@prelude:** add the four functions in §4 to the prelude listing.
- **Grammar:** add `| lambda` to `expression`, and
  `lambda := "function" "(" param_list? ")" "->" type effects? block`. Add a
  note: "`function` followed by `(` in an expression begins a lambda."
- **Diagnostics:** `BONE-PARSE-033` covers a lambda with a name, with a
  contract, `authority` or `decreases` clause, or with a parameter that has no
  type. `BONE-TYPE-042` covers a lambda that captures, takes or returns a
  capability, a bound operation, or a value that holds one. Two existing codes
  also gain cases: `BONE-TYPE-025` (assigning to a captured name) and
  `BONE-CONTRACT-003` (`old` or `result` inside a lambda).

**Wasm (the @wasm "Values" bullet and `docs/wasm-backend.md`).** A lambda value
uses the existing function-value object, `[table index][receiver]`, with a
pointer to an immutable *environment* object `[capture 1][capture 2]…` (one
`i64` per capture, then the measure cycle and measure when the lambda carries one) as the receiver. Its
table entry has the shape `(environment, parameters…, call span) -> result`,
the same as a bound operation's, so `call_indirect` is unchanged. A lambda
without captures shares one static object, as a named function value does.
Capturing a `var` local that holds a list or map needs no owner token: the
environment holds a reference, and memory is reference counted, so a later
write to the local copies first (@runtime-representation). The stable module
interface does not change: an entry point already cannot take a function
argument (`bone:argument` refuses one), and its result is `()` or `Int64`. No
closure crosses the boundary.

## 3. Decisions for the owner

1. **Syntax: `function(x: Int64) -> Int64 { … }` with all types written?**
   Recommendation: yes. It reuses the keyword and the shape of a declaration,
   needs no new token, and keeps the checker and the self-hosted front end
   simple. Alternative: a short form (`fn x => x + 1`, or omitted parameter and
   result types inferred from the expected function type). It is shorter at
   call sites, but it adds a second syntax and needs bidirectional inference.
2. **Capturing a `var` local or an `inout` parameter: snapshot, or reject?**
   Recommendation: snapshot, copied at creation and read-only inside. This is
   "data is copied", the same as `let copy = x`. Alternative: reject it with a
   new diagnostic, and require an explicit `let` before the lambda. That avoids
   any reader expecting a live reference, at the cost of a line of ceremony.
3. **Capturing capabilities: forbid for now (`BONE-TYPE-042`)?**
   Recommendation: forbid. Every lambda is then data. No move-only closures, no
   authority tracking through function values, and no capability effects in
   callback rows. This keeps the deferred "callbacks that use capabilities"
   decision separate. Alternative: a lambda that captures a capability moves
   it in, becomes move-only, and carries `op<cap>` effects in its row. That
   needs rows with authority in function types, which is a much larger change.
4. **Refine the recursion rule (lambdas belong to their function; open
   callbacks add no edge, and the edge goes where the value is chosen)?**
   Recommendation: yes. Without it, any lambda that calls `map` puts the
   prelude's `map` on a cycle with it. `map` would then need a measure, which
   it cannot state, or `diverge`. Nested `map`/`fold` over a syntax tree, the
   basic pattern of a compiler pass, would fail `BONE-CONTRACT-006`.
   Alternative: keep the current whole-program rule and let code that combines
   lambdas with higher-order functions declare `diverge`.
5. **Function types as type arguments (lists and maps of closures)?**
   Recommendation: keep them forbidden (`BONE-TYPE-032`). Generic code may
   then still copy and compare any `T`, and handler tables are written as a
   record with function fields, or as an enum plus `match`. Neither needs
   closures in a `Map`. The library functions (§4) are ordinary Bone in the
   prelude, not intrinsics. Alternative: allow function types as type
   arguments except where the generic code uses `==` on them. That needs an
   equality bound on type parameters, which the language does not have.

## 4. Implementation sketch

**Lifting.** The resolver lifts each lambda into a synthetic private function
item owned by the enclosing declaration. The item gets its own effect row,
inferred like a private function's, and its own `BONE_TYPE_FUNCTION` identity.
This reuses the existing coercion checks (`BONE-EFFECT-006`), the inference of
the row parameter from callbacks, and instance creation in Wasm. Captures
become a list of (outer local, inner local) pairs attached to the lambda
expression.

| File | Change | Lines |
|---|---|---|
| `include/bone/ast.h`, `src/parser.c` | `BONE_EXPR_LAMBDA`; `function (` in primary position; `BONE-PARSE-033` | 150 |
| `src/formatter.c` | Format a lambda like a declaration's signature and block | 40 |
| `src/hir.c` | Lambda scope: names from enclosing bodies resolve as captures; synthetic item | 200 |
| `src/typecheck.c` | Lambda type; expected-type matching; capture immutability; `BONE-TYPE-042` | 350 |
| `src/effectcheck.c` | Rows for lifted items; written rows; enclosing `E` inside lambdas | 100 |
| `src/ownership.c`, `src/contract.c` | A capture is a read (never a move); `old`/`result` inside a lambda | 60 |
| `include/bone/ir.h`, `src/ir.c` | `BONE_IR_CALLABLE_LAMBDA` (owner = enclosing callable), `BONE_IR_EXPR_LAMBDA {callable, captures}` | 250 |
| `src/ir_recursion.c` | Fold lambda edges into the owner; open-callback rule; edges at the passing site | 200 |
| `src/interpreter.c` | Closure value (reuse `as.callable.receiver` as the environment); bind captures in `invoke`; carry `(measure_cycle, measure)` | 150 |
| `src/wasm_emit*.c` | Environment object, lambda table entry with capture prologue, owner token on capture, measure word | 250 |
| `src/prelude.bone` | `map`, `filter`, `fold`, `sort_by` | 120 |
| `docs/specification.typ`, `docs/wasm-backend.md`, `README.md` | The text above | 200 |

Total: about 2,100 lines of compiler and prelude changes, plus about 600 lines of
tests.

**Prelude signatures** (ordinary Bone, generic with a row parameter):

```bone
public function map<T, U, effects E>(list: List<T>, transform: function(T) -> U effects E) -> List<U>
effects { E } ensures { length(result) == length(list) }
public function filter<T, effects E>(list: List<T>, keep: function(T) -> Bool effects E) -> List<T>
effects { E } ensures { length(result) <= length(list) }
public function fold<T, A, effects E>(list: List<T>, initial: A, combine: function(A, T) -> A effects E) -> A
effects { E }
/// Stable: elements for which neither comes before the other keep their order.
public function sort_by<T, effects E>(list: List<T>, before: function(T, T) -> Bool effects E) -> List<T>
effects { E } ensures { length(result) == length(list) }
```

`sort_by` is a bottom-up merge sort written with `while` loops and `decreases`.
It makes O(n log n) comparisons. Because the algorithm is fixed Bone code, an
inconsistent comparator gives the same permutation in both back ends.

**Hard parts.**

- *Captures through nested lambdas.* An inner lambda's capture of an outer
  function's name is also a capture by the middle lambda. The resolver must
  propagate capture sets outward, in first-occurrence order.
- *Effect inference in a cycle.* A lambda's row can depend on the enclosing
  function's inferred row, for example a private recursive function that
  creates a lambda calling itself. Lifted items join the existing fixed-point
  inference, so no new mechanism is needed. Tests must cover the case.
- *The recursion rule.* The value check at the passing site ("a function name,
  a lambda, a `let` of one, or an open callback") is made on IR expressions
  after lowering. The soundness argument goes in a comment in
  `ir_recursion.c`. Every infinite chain through an open callback passes
  through the function that named or created the value, which has the naming
  edge. Any other value pays the whole-program edge where it is passed. The
  self-application case (`record R { f: function(R) -> Int64 … }`,
  `loop(R { f = loop })`, and the same through `apply(r.f, r)`) must still be
  `BONE-CONTRACT-006`.
- *Wasm monomorphization.* A lambda instance is keyed by the enclosing
  instance's type arguments. The lambda's table entry must be registered for
  every instance that evaluates it.

**Commit order** (each commit passes the fast suite in both builds and updates
the spec section it implements):

1. **Recursion rule for open callbacks** on existing named function values:
   `ir_recursion.c`, spec @recursion. Tests: a higher-order `apply<effects E>`
   called from a function it calls back needs no measure, and the
   self-application programs are still rejected.
2. **Lambdas without captures**: parser, formatter, HIR lifting, typecheck,
   effects, IR, interpreter, and a Wasm static object. A lambda that uses an
   enclosing local gets a temporary `BONE-TYPE-042` in this commit only.
3. **Captures**: environment objects in both back ends, snapshots of `var` and
   `inout`, nested lambdas, lambdas in generic functions, owner tokens, and
   `BONE-TYPE-042` for capabilities.
4. **Lambdas in the recursion graph**: folding edges into the owner, and the
   carried measure in both back ends.
5. **Prelude `map`/`filter`/`fold`/`sort_by`**: delete the Later row, update
   @not-part, and convert one example in `examples/` to use `sort_by`.

## 5. Tests

**`tests/programs/`** (each runs in the interpreter and in Wasm, with expected
output):

- `lambda_basic`: an immediately passed lambda, a lambda in a `let` that is
  called twice, a lambda in a record field, and a lambda returned from a
  function and called by the caller.
- `lambda_capture_snapshot`: capture a `var`, change it afterwards, and show the
  old value. Capture an `inout` parameter, and check the caller's write-back is
  unaffected. In a `for` loop, collect lambdas into record fields and check each
  sees its own iteration's value.
- `lambda_capture_collections`: capture a `var` list, then append to the list
  after capture. Check that the lambda sees the old list and the local sees the
  new one; this exercises the Wasm owner token. Capture a map, and a text that
  is then extended with `+=`.
- `lambda_nested_and_generic`: a lambda inside a lambda capturing from both
  levels, and a lambda inside `function wrap<T>` using `T`, instantiated at two
  types.
- `lambda_effects`: an inferred `panic` row through `apply<effects E>`. A lambda
  that does `fail Problem.x`, called through `map` under `try … recover`. A
  lambda with a written `effects { pure }`.
- `lambda_runtime_errors`: overflow inside a lambda called from `map`. Expect
  identical stderr and span in both back ends.
- `lambda_recursion_measure`: `function depth(t: Tree) -> Int64 decreases {
  size(t) }` using `fold(t.children, 0, function(deepest: Int64, child: Tree) -> Int64 { max(deepest, depth(child)) })`
  passes. A variant whose measure does not shrink stops with
  `BONE-RUNTIME-DECREASES-VIOLATION`, located at `depth`'s measure.
- `prelude_list_functions`: `map`, `filter` and `fold` on empty and non-empty
  lists. `sort_by` on 0, 1, 2 and 1,000 elements, on reversed input and on
  input with duplicates (stability shown by sorting pairs on their first
  element). Also an inconsistent comparator, whose output is pinned and must
  be identical in both back ends.
- `lambda_in_contract`: an `ensures` that uses `sort_by` with a lambda, and
  a violated variant.
- `function_values_rejected` (extend): a list of lambdas (`BONE-TYPE-032`).

**C unit tests** (`tests/frontend_tests.c`, `typecheck_tests.c`,
`effectcheck_tests.c`, `contract_tests.c`, `ir_tests.c`, `formatter_tests.c`):

- `BONE-PARSE-033`: `function f(x: Int64) -> Int64 { x }` inside a body; a
  lambda with `requires`; a lambda with `decreases`; a parameter without a
  type; a missing `->` result type.
- `BONE-TYPE-042`: capturing a `capability Console` parameter, a bound
  operation `console.write`, a record holding a capability, and a lambda
  parameter of capability type.
- `BONE-TYPE-025`: assigning to a captured `var` inside the lambda;
  `BONE-OWNERSHIP-004`: passing a captured name as `inout`.
- Type mismatch: a lambda's parameter type or mode differs from the expected
  function type, and a lambda passed where a non-function is expected.
- `BONE-EFFECT-006`: a `panic` lambda passed for a `pure` closed callback.
  `BONE-EFFECT-002`: a written `effects { pure }` with `panic` in the body.
- `BONE-CONTRACT-003`: `old(x)` and `result` inside a lambda inside `ensures`.
- `return` inside a lambda returns from the lambda, and `break` inside a
  lambda that is inside a loop is the existing "loop exit outside a loop".
- Recursion, with no `BONE-CONTRACT-006`: a lambda calling `map` inside `map`;
  a measured function passing a lambda that calls it.
- Recursion, with `BONE-CONTRACT-006`: self-application through a record
  field; `apply(r.f, r)` (a field passed for an open callback); a lambda in
  an unmeasured function that calls that function.
- Formatter: lambda spacing, a multi-line lambda body as an argument, and the
  trailing-comma rule for its parameters.

## 6. What it does NOT do

- No capture of capabilities and no move-only closures. Callbacks still cannot
  use capabilities.
- No capture by reference. A lambda never sees or makes later changes to a
  variable.
- No lists, maps or generic type arguments of function type, and no equality on
  function values.
- No generic lambdas, no lambdas with contracts, and no recursion of a lambda
  on itself, since it has no name.
- No inference of parameter or result types, and no short syntax.
- No structural-recursion exemption through a lambda. Recursion on parts of a
  parameter still needs `for` or `match` in the function itself, not
  `map(children, …)`.
- No function values across the Wasm boundary, and no change to the module
  interface.
- No lazy sequences or iterator protocol. `map` and `filter` build lists
  eagerly, so `for` keeps its termination argument.
