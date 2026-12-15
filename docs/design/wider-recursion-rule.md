# Design: a wider rule for recursion without a measure

Status: accepted and implemented. The owner decided on 2026-12-15 to widen
the rule and decided all five decisions (§3): decision 2 with the widening
of §3.2 (a recursive helper counts when it is not on the caller's cycle),
decision 3 with the fix of §3.3 (the calls that pass a part that is not
strict form no cycle), and decision 5 (§3.5), moved here from "Not now".
The specification (`docs/specification.typ`, Recursion) states the rule;
`src/ir_recursion.c` implements it.

## 1. Summary

- Today a cycle of calls needs no `decreases` when one parameter of each
  function on it can be chosen so that every call along the cycle passes a
  *strict part* of the caller's chosen parameter: a field, an element, a
  name a `match` binds inside a constructor pattern, an element a `for`
  binds (specification, Recursion; `structural` in `src/ir_recursion.c`).
- Three widenings, each sound because values are finite trees:
  1. **`let`.** A name a `let` or `let … else` binds from a part is a part;
     the value of a `match`, `if` or block is a part when every branch that
     completes yields one, and a strict part when every such branch yields a
     strict part.
  2. **Helpers.** A call of a pure, non-recursive function whose every result
     is its parameter or a part of it (the compiler infers this; no
     annotation) is a part of the argument: not strict on its own, strict
     when the argument is.
  3. **Non-strict calls.** A call may pass the chosen parameter unchanged, or
     a non-strict part of it, as long as every cycle of calls still passes a
     strict part somewhere: the non-strict calls must not form a cycle among
     themselves.
- 4. **Depth counters** stay. Nothing new for `decreases { deepest() - d }`.
- 5. **One-field variants.** A variant with exactly one field built around a
  strict part is a part, not strict (§3.5).
- No new syntax, no new diagnostic code, no change to either back end or to
  run-time measure checks. The change is confined to the analysis in
  `src/ir_recursion.c` and the Recursion section of the specification.
- What it buys at once is smaller than it looks. Of the 81 function measures
  in `compiler/` and `examples/`, 44 recurse on something other than a value
  they were given (a token cursor, type definitions looked up in tables, the
  file system) and no structural rule can apply to them. The other 37 walk a
  syntax tree, and decisions 1 to 3 remove each obstacle they were written
  for. But every one of those 37 also sits in a cycle with a construct no
  decision covers (a node rebuilt around a part, a lambda body looked up in
  a table, a list built from parts), so **no measure goes away without a
  follow-up change in `compiler/`**. §2.4 lists those constructs; with them
  rewritten, all 37 measures and the depth parameter `d` they thread can go.

## 2. Evidence

### 2.1 Counts

`decreases` written on a function (not on a loop), at commit `74231cf8`:

| Where | Count |
| --- | --- |
| `compiler/` | 77 |
| `examples/` | 4 (`json/read.bone` 3, `word_count/count.bone` 1) |
| `src/prelude.bone` | 0 |
| **Total** | **81** |

Every other `decreases` in these trees is on a `while` or `loop`, or in a comment
or a string.

### 2.2 Why each measure was needed

| Class | Sites | Measure | Structural? |
| --- | --- | --- | --- |
| A. Parser descent over a token cursor | 28: `parse_expressions.bone` 18, `parse_statements.bone` 6, `parse_types.bone` 4 | `deepest() - d` | No. The parser (`p: inout Parser`) recurses on its position; nothing it is given gets smaller, and a call may consume no token before recursing. |
| B. Bounded look-ahead and pattern nesting in the parser | 4: `pattern_depth` / `alternative` (`parse_patterns.bone:44,75`), `look_type` / `look_type_list` (`parse_types.bone:188,233`) | `2 * (64 - depth) (+ 1)`, `2 * (256 - depth) (+ 1)` | No. Token positions again; mutual recursion encoded by hand. |
| C. JSON reader | 3: `parse_value`, `parse_array`, `parse_object` (`examples/json/read.bone`) | `2 * (deepest() - depth) (+ 1)` | No. Position in the input (`at: inout Int64`). |
| D. Type checker, expression cycle | 36: `type_blocks.bone` 8, `type_calls.bone` 10, `type_expressions.bone` 18 | `deepest() - d` | Yes in substance: it walks `Expr`, `Block`, `Statement`. Blocked today by decisions 1 to 3 and by §2.4. |
| E. `needs_context` | 1 (`type_expressions.bone:610`) | `256 - depth` | Yes in substance, walks `Expr`. Blocked by decisions 1 and 2 and by §2.4. |
| F. Walks of types through the checker's tables | 6: `has_capability`, `reaches`, `equality_supported`, `has_value` (`type_rules.bone`), `inhabitation`, `fields_inhabitation` (`type_blocks.bone:376,409`) | `256 - depth`, `64 - depth`, `2 * (64 - depth) (+ 1)` | No. They expand a named type into its definition (`member_template(ty, c.representations[declaration])`, `record_fields(c, definition)`); types may be recursive, so a stack, a path and a depth bound end them. |
| G. File system | 3: `discover`, `add_dependencies` (`compiler/load.bone:156,182`), `walk` (`examples/word_count/count.bone:67`) | `depth`, `budget` | No. A directory tree read through a capability. |

A + B + C + F + G = 44 sites that no structural rule can reach. D + E = 37
that one could.

### 2.3 What the current rule misses, in D and E

Quoted from `compiler/` at `74231cf8`.

**`let … else` from a part** (decision 1). `call_type` takes the node and
destructures it; everything it recurses on comes from the `let`:

```bone
function call_type(c: inout Checker, d: Int64, key: (Int64, Int64, Int64), expression: Expr) -> Ty effects { pure }
decreases { deepest() - d }
{
    let call(call_span, callee, arguments, receiver_marked) = expression else { return Ty.error }
    ...
    var callee_type = plain_type(inout c, d + 1, callee)
```

Others in the cycle: `let field(_, base, name) = bare(callee) else`
(`type_calls.bone:342`, `method_call`), `let some(arms) = recovery else`
(`type_blocks.bone:976`, `try_type`), `let some(otherwise) = else_branch
else` (`type_expressions.bone:702`, `conditional_type`), and in
`needs_context` `let field(_, base, name) = bare(callee) else`
(`type_expressions.bone:642`) and `let some(otherwise) = else_branch else`
(`:655`). Six sites; a binding test (`if e is some(x)`) already counts,
since the IR makes it a `match`.

**A `let`-bound `if`** (decision 1, in part). `conditional_type`:

```bone
let (first_branch, second_branch) = if swapped { (otherwise, then_branch) } else { (then_branch, otherwise) }
```

Every branch yields parts, but as a tuple built in the function; decision 1
does not cover a tuple literal (§6), so this one line is rewritten as two
`let`s.

**A helper that returns a part of its argument** (decision 2). Every
expression the checker sees goes through `contextual`, which strips
parentheses first:

```bone
function contextual(c: inout Checker, d: Int64, written: Expr) -> Ty effects { pure }
decreases { deepest() - d }
{
    ...
    let expression = bare(written)
    ...
    let ty = match expression {
```

```bone
function bare(expression: Expr) -> Expr effects { pure } {
    return match expression {
        parenthesized(_, inner) => bare(inner)
        _ => expression
    }
}
```

`bare` may return its argument unchanged, so `expression` is not a strict
part of `written`; but every arm of the `match` binds strict parts of
`expression`, hence of `written`. Uses on the cycle: `type_expressions.bone:95`
(`contextual`, the hub of the whole cycle), `:614` (`needs_context`),
`type_calls.bone:342`, `type_expressions.bone:642`. Note that **`bare` is
itself recursive** (§3.2).

**The same value passed on** (decision 3). Half the functions of the cycle
are layers that pass their expression unchanged to the next:

```bone
function plain_type(c: inout Checker, d: Int64, expression: Expr) -> Ty effects { pure }
decreases { deepest() - d }
{
    return expected_type(inout c, d + 1, expression, Ty.unknown)
}
```

`statement_type → plain_type → expected_type → contextual`, `body_type`,
`expression_expected`, `guard_type`, `fail_statement`, `assignment_effect`
(10 such edges, from 8 functions), and `contextual → call_type` passes
`bare(written)`. The resolver met the same wall earlier and merged
functions to get around it (`compiler/README.md`: "where two of these called
one another with the same value, they are merged into one function
(`expression` takes a flag …) or take the whole record (`loop_clauses`)").

**Mutual recursion over a depth** (decision 3, measured case):

```bone
function inhabitation(c: Checker, ty: Ty, stack: List<Ty>, depth: Int64, steps: inout Int64) -> Int64 effects { pure }
decreases { 2 * (64 - depth) }
{
    if depth >= 64 || steps >= 1024 { return 3 }
    ...
    if kind_of(c, definition) == DeclarationKind.record_ {
        return fields_inhabitation(c, ty, definition, record_fields(c, definition), deeper, depth + 1, inout steps)
    }
    ...
}

function fields_inhabitation(c: Checker, owner: Ty, definition: Int64, fields: List<Field>, stack: List<Ty>,
    depth: Int64, steps: inout Int64) -> Int64
effects { pure }
decreases { 2 * (64 - depth) + 1 }
{
    for field in fields {
        let field_type = match get(c.written, written_key(c, definition, field.written)) {
            some(ty) => member_template(owner, ty)
            none => Ty.unknown
        }
        let child = inhabitation(c, field_type, stack, depth, inout steps)
```

Under decision 3 this cycle is **still not accepted** without a measure, and
should not be: neither call passes a part of anything. `record_fields(c,
definition)` and `member_template(owner, ty)` come from the checker's
tables, and a recursive type (`enum Chain { end, link(value: Int64, rest:
Chain) }`) makes the walk revisit its start; only `stack`, `steps` and the
depth bound end it. Decision 3 applies to parts, and `depth` is an `Int64`.
So the measure, and its `2 * … + 1` encoding, stay (decision 4; lexicographic
measures in §9). The same holds for the other pairs encoded this way:
`pattern_depth` / `alternative`, `look_type` / `look_type_list`, and the JSON
reader, 9 functions in all.

**Depth counters** (decision 4). `compiler/README.md`: "The functions of the
expression parser call one another through a cycle that each token can enter
again, so each takes a depth `d`, passes `d + 1` to every call in the cycle,
and declares `decreases { deepest() - d }`." 64 functions do this (A and D);
`deepest()` is 1 000 000, so the measure is a promise, checked at run time,
not a limit anyone reaches. The real nesting limits are separate
(`c.depth >= 256` gives `BONE-TYPE-007`).

### 2.4 What else blocks D and E

Decisions 1 to 3 are necessary for D and E but not sufficient. These
constructs, in the same cycles, are covered by none of them. Decision 5
(§3.5) later covered the first two rows, except `type_expressions.bone:61`
(`body_of`), which builds `Expr.block(body)` around its parameter itself,
not a strict part of it.

| Construct | Sites | Why it is not a part | Rewrite in `compiler/` |
| --- | --- | --- | --- |
| A node rebuilt around a part, `Expr.block(b)` | 7: `type_blocks.bone:101,184,227`, `type_expressions.bone:61,656,701,1161` | A value the function builds. It is no larger than what `b` came from, but the rule does not count sizes (§9). | Call `block_type` on the `Block`, or give `plain_type` / `statement_type` a `Block` entry. |
| `field_value(field)`, which returns `field.value` or a new `Expr.name(field.name)` | 10 calls in `type_calls.bone` (613 – 757) | The second result is built, so the helper has no summary. | Match `field.value` at the call; the shorthand is a name, which needs no recursion. |
| `shape(c, expression)`, a `Shaped` tree built from the expression, with a new `Expr.boolean` in it | 2: `type_expressions.bone:156,161` | Built. | Walk `&&` and `is` on the `Expr` itself. |
| `flat`, a list of the map's keys and values built in a `var` | 1: `type_expressions.bone:192` | Built, and a `var`. | Pass `entries`. |
| `lambda_type(c, d, span)` takes the lambda's body from `c` | 1: `type_expressions.bone:196` | Looked up in a table. | The `lambda` node carries `body: Block`; pass it. |
| Functions that recurse on two or more separate parameters (`binary_type(left, right)`, `match_type(value, arms)`, `conditional_type`, `loop_effect`, `binding_effect`, `assignment_effect`, `try_type`, `method_call`, `record_type`, `update_type`, `index_type`) | 11 functions | The rule chooses one parameter per function, and neither part is a part of the other. | Pass the node and destructure it with `let … else`, as `call_type` does (decision 1 makes this free). |
| `needs_context` collects operands in `var arguments` | 1 | A `var`, and a built list. | Recurse in each arm. |

## 3. Decisions

### 3.1 Decision 1: `let`, `let … else`, and `let`-bound `match` and `if`

**Decided by the owner on 2026-12-15.** A name bound by `let … else`, or by a
`let` whose value is a `match` or `if`, is a strict part when every branch
that completes yields a strict part of the same parameter.

In full, as the specification text in §4 states it:

- A `let` or `let … else` whose value is a part binds a name the pattern
  holds inside a variant, record or tuple pattern as a strict part, and a
  name bound to the whole value as the same kind of part as the value.
  So `let call(_, callee, arguments, _) = expression else { … }` makes
  `callee` and `arguments` strict parts of `expression`, and
  `let inner = tree.left` makes `inner` one.
- The value of a `match`, `if` or block is a part when the value of every
  branch that completes is a part of the same parameter, and a strict part
  when every one is strict. A branch that leaves (`return`, `fail`, `panic`,
  `break`, `continue`, or any expression of type `Never`) does not count:
  `let inner = match t { node(l, _) => l, leaf => return 0 }`.
- The non-strict case (every branch a part, some not strict) is what the
  owner's wording leaves out. It is included because decisions 2 and 3 give
  non-strict parts a use; it adds nothing to the check.
- A name bound by `var` is never a part; it can be assigned.

Alternatives: count only `let … else` and leave `match` and `if` results out
(simpler, misses `let inner = match …`); count `var` when it is never
assigned (the check already knows "assigned to", but a `var` that is never
assigned should be a `let`).

Sites: the 6 `let … else` sites of §2.3 in D and E. No measure goes on its
own (§2.4).

### 3.2 Decision 2: helpers that return a part of a parameter

**Decided by the owner on 2026-12-15, with the widening below.** Infer a
summary for pure helpers: "the result is the parameter or a part of it",
non-strict. Combine it with a strict step elsewhere. No annotation. A
recursive helper also gets a summary, as long as it is not on the caller's
cycle, so `bare` counts.

- A *helper* is a function on no cycle, with `effects { pure }`, with a
  parameter `p` that is not `inout` and not assigned to, such that every
  value it returns (`return e`, and the body's value) is a part of `p` by
  these same rules. The compiler finds `p`; at most one is used, the first.
- A call of a helper, made on a cycle, is a part of the argument passed for
  `p`: strict when that argument is a strict part, non-strict otherwise. So
  `bare(written)` is a part of `written`, and `bare(callee)` with `callee` a
  strict part is a strict part.
- Helpers are summarized in order, callees first (the call graph without
  cycles is a DAG), so a helper may call another helper.
- Strict summaries ("always a strict part", as for `fn left(t) = t.left`)
  are not inferred: a non-strict summary is the agreed rule, and `t.left`
  written at the call already counts.

**Gap in the rule as first agreed, closed by the widening the owner took.** `bare`, the helper that
motivated this decision, is itself recursive (`parenthesized(_, inner) =>
bare(inner)`), and so is `bare` in `parse_expressions.bone:245`. "Non-
recursive" therefore excludes the case it was meant for, and `contextual`
stays blocked. The smallest widening: also summarize a function on a cycle
that does not include the caller, assuming its summary for its own
recursive calls while checking its body. That is sound by induction on the
length of the evaluation of a call that returns: the value a recursive call
returns is, by induction, a part of the argument it was given, which is a
part of `p`. A call that does not return passes no value. **Decided by the
owner on 2026-12-15: the widening is taken.** As implemented, a component of
the call graph is summarized callees first; every parameter that may be
chosen starts as a candidate, its own calls are assumed to return a part of
their argument for every remaining candidate, and candidates whose results
fail the check are dropped until none does. A call of a helper is a part of
the argument for any parameter in its summary (the strongest of them), not
only the first.

Alternatives: an annotation (`ensures { result part of p }` or similar),
which would be new syntax for something the compiler can see; no helpers at
all, which leaves every `bare` call blocked.

Sites: `bare` at `type_expressions.bone:95,614,642` and
`type_calls.bone:342`, 4 calls, all only with the widening. `field_value`
(10 calls) gets a summary through decision 5.

### 3.3 Decision 3: calls that pass the same value or a non-strict part

**Agreed position (owner, 2026-12-15):** accept a cycle when every edge passes
the same value or a part of it for the chosen parameter, and at least one
edge passes a strict part. **Decided by the owner on 2026-12-15 with the fix
below:** the calls that pass a part that is not strict must not form a cycle
among themselves; the `f` / `g` program is rejected with
`BONE-CONTRACT-006`.

**Soundness problem.** "At least one edge" of a group of mutually recursive
functions is not enough when the group has more than one cycle. Here every
call passes a part and one passes a strict part, yet `g(t)` calls itself
forever:

```bone
enum Tree { leaf, node(left: Tree, right: Tree) }

function f(t: Tree) -> Int64 effects { pure } {
    return match t {
        leaf => 0
        node(l, _) => g(l)          // strict
    }
}

function g(t: Tree) -> Int64 effects { pure } {
    if t is node(_, _) { return g(t) }   // same value: loops for ever
    return f(t)                          // same value
}
```

**Smallest fix**, keeping the position: every *cycle* of calls must include a
call that passes a strict part. Equivalently, and that is how it is checked
and stated: **the calls that pass a part that is not strict do not, by
themselves, form a cycle.** In the example, `g → g` is such a cycle, and the
program needs a measure. With one function and one call this is the agreed
rule exactly; it differs only for groups with several cycles.

Why the fixed rule ends: let `size` count the constructors of a value
(a variant, record, tuple, list, map or element of one is one plus its
fields; anything else is one). A part is no larger, and a strict part is
smaller, than what it is a part of. Along any chain of calls in the group,
the size of the chosen argument never grows. The non-strict calls form no
cycle, so a chain of more than `n` calls, `n` the number of functions in
the group, includes a strict one, and the size falls. Sizes are natural
numbers, so the chain is finite.

What stays as today: one chosen parameter per function, searched for by the
compiler; it must not be `inout` or assigned to; a call through a function
value or a function named as a value never satisfies the rule; a cycle
through a contract must satisfy it (it cannot use a measure).

`inhabitation` / `fields_inhabitation` under it: not accepted, and
correctly so (§2.3). Neither call passes a part: `record_fields(c,
definition)` and `member_template(owner, ty)` read the checker's tables.
The rule is about parts, not about integers; `depth` passed unchanged on
one edge and `depth + 1` on the other is the measured case, and keeps its
`decreases`. What *would* let it drop the `2 * … + 1` encoding is a
lexicographic measure, listed in §9.

Alternatives: full size-change termination (a thread per parameter,
closure of size-change graphs): accepts more, including a function that
recurses on two parameters in turn, but is not a paragraph to explain or a
page to port. Several chosen parameters per function, with the largest as
the size: sound, covers the 11 multi-part functions of §2.4 without a
rewrite, but makes the search over choices exponential (§9).

Sites: the 10 same-value edges and `contextual → call_type` of §2.3, from 9
functions of D. No measure goes on its own (§2.4).

### 3.4 Decision 4: depth counters

**Decided by the owner on 2026-12-15.** Nothing new; the remaining
`deepest() - d` measures stay explicit.

- Classes A and C (31 sites) recurse on a token cursor. A depth counter is
  the honest measure there, and a structural rule cannot replace it.
- Class D (36 sites) threads `d` only to have a measure. After decisions 1
  to 3 and the rewrites of §2.4, the cycle recurses on parts of its syntax
  tree and `d` can be deleted from all 36 signatures and every call. That is
  a change in `compiler/`, not in the language, and is listed as a
  follow-up (§7).
- No bounded-depth idiom (recognizing `if depth >= K { return … }` plus
  `depth + 1`) and no built-in depth: either would be a second way to write
  what `decreases { K - depth }` already says, and is checked at run time.

### 3.5 Decision 5: a variant with one field built around a strict part

**Decided by the owner on 2026-12-15** (moved from "Not now", §9). A variant
of an enum with exactly one field, built around a strict part, is a part,
never a strict one. Built around anything else (the parameter itself, a
part that is not strict, another such variant) it is not a part.

- Why only variants. The `compiler/` sites are `Expr.block(b)` (7 sites) and
  `Expr.name(field.name)` in `field_value` (10 calls); both are variants with
  one field. No site builds a one-field record or a distinct value around a
  part, so neither is included: the smallest rule that covers the sites.
- Soundness, by the size of §3.3: a one-field variant built around a strict
  part `s` of `v` has size `1 + size(s) <= size(v)`, so it is no larger than
  `v` and is a part of whatever `v` is a part of. It is not strict, since it
  may have the size of `v`. Built around a part that is not strict it could
  be one larger than the parameter, so it is not a part, and a variant around
  such a variant is not either.
- With decision 2, `field_value` is a helper: `value` is a strict part of
  `field` and `Expr.name(field.name)` a one-field variant around one.

## 4. Specification text

The text below is the proposal as first written; the specification
(Recursion) now holds the decided text: the helper item without "on no
cycle" (a helper is not on the cycle being checked), the item for one-field
variants, and the size argument.

Replaces the paragraph that begins "*Recursion on parts of a parameter needs
no measure.*" in @recursion, and the example after it stays. The sentence
in brackets is dropped if the owner takes the widening of §3.2.

```typst
*Recursion on parts of a parameter needs no measure.* A cycle needs none when one parameter of each function on it can be chosen so that every call along the cycle passes, for the callee's chosen parameter, a _part_ of the caller's chosen parameter, and the calls that pass a part that is not strict do not by themselves form a cycle. So every cycle of calls passes a strict part at least once.

A value is a part of itself. A _strict part_ of a value is a field or element of it (`tree.left`, `pair.0`, `items[i]`, `wrapped.value`), a name a `match` on it binds inside a variant, record or tuple pattern, an element a `for` over it binds, or a part of any of those; a part of a strict part is strict. Besides, a part of the chosen parameter is:

- a name a `let` or `let … else` binds from a part: a name its pattern binds inside a variant, record or tuple pattern is a strict part, and a name bound to the whole value is the same kind of part as the value;
- the value of a `match`, an `if` or a block, when the value of every branch that completes is a part of the parameter; it is a strict part when every one is. A branch that returns, fails, panics, breaks or continues does not complete;
- a call of a _helper_ whose argument for the helper's parameter `p` is a part: a strict part when that argument is one. A helper is a function with `effects { pure }`[, on no cycle,] whose every result is, by these rules, `p` or a part of it, where `p` is not `inout` and is not assigned to.

A name bound by `var`, and a value the function builds (a record, variant, tuple, list or map it writes), is not a part. The chosen parameter must not be `inout` or assigned to. Values are finite (@records), and a part is never larger than what it is a part of, so such a cycle ends. A call through a function value, or a function named as a value, never satisfies the rule. A capability operation's parameters include the capability it is called on, `Self`; a wrapper's source (@wrappers) is a strict part of it. So a wrapper's operation that calls an operation on its source, directly or through an interface, recurses on a part of `Self`: a chain of wrappers that each call through to their source needs no measure, since the chain is finite. Widened by the owner on 2026-12-15.
```

A second example, after `sum`:

````typst
```bone
function depth(chain: Chain) -> Int64 effects { pure } {
    let link(_, rest) = chain else { return 0 }
    return 1 + measured(rest)
}

function measured(chain: Chain) -> Int64 effects { pure } {
    return depth(chain)
}
```
````

`depth` passes a strict part, `rest`, bound by `let … else`; `measured`
passes its parameter unchanged.

In the table of status of contract features, the row "Measures for
recursion" stays; add nothing (the rule is part of `BONE-CONTRACT-006`).

## 5. Diagnostics

No new code. `BONE-CONTRACT-006` keeps its two messages. A cycle that is
rejected only because its non-strict calls form a cycle gets the same
message as any other unmeasured cycle ("a recursive function needs
'decreases' unless it declares the 'diverge' effect"); pointing at the
offending call would need the search to report why it failed, which it
does not today, and is not proposed.

## 6. Implementation notes (`src/ir_recursion.c`)

All of it is in the "Structural recursion" section; the graph, Tarjan and
the measure path do not change.

- **Marks.** `marks` today hold 2 for the input itself and 1 for a strict
  part. Make them two kinds: `PART` (no larger) and `STRICT` (smaller), with
  the input itself `PART`. `place_mark`: a place with projections rooted in
  a `PART` or `STRICT` local is `STRICT`; without projections it is the
  local's mark.
- **`part_of(expression)`**, a new function returning none, `PART` or
  `STRICT`: a place as above; `BONE_IR_EXPR_MATCH`, `BONE_IR_EXPR_IF` and
  `BONE_IR_EXPR_BLOCK` the meet of the branches whose type is not `Never`
  (none if any completing branch is none, `STRICT` if all are, else
  `PART`); a call of a summarized helper the argument's mark; anything else
  none. `edge_holds` calls it on the argument instead of `place_mark` and
  returns the kind.
- **`let`.** In `find_parts`, on `BONE_IR_EXPR_BLOCK`, for each
  `BONE_IR_STATEMENT_LET` (with or without `else_block`): if the local is
  not `mutable` and `part_of(expression)` is not none, mark `local` with it,
  or call `mark_pattern` on `pattern` with the kind (a binding at the top of
  the pattern gets the kind, bindings below a constructor `STRICT`, as
  `mark_pattern` already does for `match`). `mark_pattern` changes so that a
  top-level binding of a `PART` scrutinee is marked `PART` (today it is left
  unmarked).
- **Order.** A `let` may read a name a `match` binds further down the same
  walk. Walk the body again until no mark changes. Marks only grow and there
  are two kinds, so this ends: each pass adds a mark or is the last.
- **Helpers.** Before the cycles are checked, summarize every callable with
  `cycle == 0` and a pure effect row, in an order with callees first (the
  components are already numbered by Tarjan in reverse topological order).
  For each input that is not `inout` or assigned, run the marks walk with
  that input as the only root; the summary is that input if `part_of` of
  every `return` value and of the body's value is not none. With the
  widening of §3.2, also summarize members of cycles, treating their own
  recursive calls as summarized while checking. Store one input index per
  callable, `BONE_IR_NONE` for none.
- **Search.** `choose` stays a backtracking search with its budget. An edge
  holds when its kind is `PART` or `STRICT`. When every member has a chosen
  input (`member == member_count`), collect the edges whose kind is `PART`
  and run a depth-first search over the members for a cycle among them; if
  one exists, backtrack. The existing incremental check stays as is, since
  "holds" is still decided per edge.
- Every program accepted today is accepted: an edge that held as `STRICT`
  still does, and a search that succeeded had no `PART` edges.
- The Bone port has no recursion check yet (`compiler/type_survey.bone`
  builds call edges only); when it gets one, it ports this section. The
  rule is a marks walk, one meet, one summary per function and one cycle
  test, about 150 lines of C added.

## 7. Tests

Programs in `tests/programs/`, each run in both back ends, accepted without
a measure and printing a result:

- `recursion_let_parts`: `let link(_, rest) = chain else { … }` then a call
  on `rest`; `let inner = tree.left`; `let inner = match t { node(l, _) =>
  l, leaf => return 0 }`; `let next = if flag { t.left } else { t.right }`.
- `recursion_helper_part`: a pure helper `strip(e)` that returns `e` or a
  field of it (non-recursive), used as `walk(strip(e).inner)` and as
  `let x = strip(e)` then `match x` and recursion on a bound name.
- `recursion_same_value`: a chain of three functions where two pass their
  parameter unchanged and one passes a strict part, in the shape of
  `statement_type → plain_type → expected_type → contextual`.

- `recursion_wrapped_part` (decision 5): `Expr.block(body)` with `body` a
  strict part, and the helper `field_value` of §2.4.

As implemented, `recursion_helper_part` also uses the recursive helper
`bare`, and the rejected cases live in `tests/programs/recursion_rejected`
(the `f` / `g` program of §3.3, and a one-field variant built around the
parameter on a cycle, which never ends) and next to the other recursion
cases in `tests/compilation_tests.c` (`BONE-CONTRACT-006` reported):

- a function that calls itself with its parameter unchanged;
- a `var` bound to a part and then passed;
- a value built from parts (a tuple, a two-field variant) passed, and a
  one-field variant around a one-field variant around a strict part;
- a helper that is not `pure`, a helper that may return a built value, and
  a function on the caller's own cycle used as a helper;
- `let` from a part where one completing branch yields a value that is not
  a part.

Existing recursion programs (`call_mutual_recursion`, `list_recursion`,
`recursive_enum`, `capability_wrapper_recursion`, `contract_in_recursion` …)
keep passing unchanged.

Measured after the implementation, at the commit that adds decision 5:
deleting any one of the 77 function measures in `compiler/` or the 4 in
`examples/` alone, and deleting all 37 of classes D and E together, still
fails `bone check` with `BONE-CONTRACT-006`, except `expression_expected`
(`type_expressions.bone:67`, on no cycle) and `has_value`
(`type_rules.bone:752`, recursion on the elements of a `Ty`), which the rule
before this change already accepted without their measures. The edges of
the D cycle that no choice of parameters makes a part are the rows of §2.4
that remain: `shape` (2 calls from `contextual`), `lambda_type → body_of`,
the tuple `let` in `conditional_type`, and the functions that recurse on
several parameters (`conditional_type`, `loop_effect`, `match_type`,
`try_type`, `shaped_type`).

## 8. Commits

No question is open: the owner took the widening of §3.2.

1. `let`, `let … else` and branch values as parts (decision 1): the marks
   change, `part_of`, the `let` handling, the tests for it, the
   specification paragraph without the helper and non-strict clauses.
2. Non-strict calls (decision 3, with the fix): the cycle test in the
   search, the `f` / `g` test, the "same value" program, the specification's
   first sentence.
3. Helpers (decision 2, with the widening): summaries, their tests, the
   helper item in the specification.
4. One-field variants (decision 5): the variant item, its tests and the
   size argument in the specification; this document.
5. Follow-up in `compiler/`, separate and optional: the rewrites of §2.4,
   then delete `d` and the measure from the 36 functions of class D and
   `depth` from `needs_context`, and update `compiler/README.md`. Check with
   `bone check compiler` and the C/Bone type-check comparison. Done: the
   37 measures are gone, and `d` with them. `needs_context` keeps its
   `depth`, not as a measure but as the limit of 256 the C function has.

Each commit passes the fast suite in the default and the Wasm build.

## 9. Not now

- **Tuples of parts.** `let (a, b) = if s { (x, y) } else { (y, x) }` with
  every element a part. One site (`type_expressions.bone:713`); two `let`s
  say the same.
- **Several chosen parameters per function** (size = the largest). Covers
  the 11 functions of §2.4 that recurse on two separate parameters, but the
  search becomes one over subsets. Passing the node and destructuring it
  with `let … else` does the same with decision 1.
- **Lexicographic measures**, `decreases { 64 - depth, 1 }`, compared in
  order. Would replace the `2 * x + 1` encodings in 9 functions (§2.3) but
  remove none, and touches the parser, the checker, the IR and both back
  ends' run-time checks. The encodings are correct and checked at run time.
- **Full size-change termination.** More programs, not one paragraph.
- **Strict helper summaries** and annotations on helpers.
