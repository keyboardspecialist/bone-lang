# Bone cheat sheet

A file starts with `module a.b`, then `use a.b.Name` lines (one public name each), then declarations; a directory of `.bone` files is a package. Declarations are private unless `public`; `///` above one is its documentation. Newlines end statements (no semicolons). `Int64` is the only number type (overflow and division by zero stop the program). A refined type states an invariant of its values, and may wrap a record (`type Order = refined RawOrder where self.total >= 0`): `Order(raw)` stops the program when the predicate is false, `order.value.total` reads a field, and the invariant holds for every value of the type. Commands: `bone check DIR`, `bone test DIR`, `bone run DIR -- ARGS...`, `bone fmt DIR`.

```bone
module demo.basics

public record Item { name: Text, cents: Int64 }
public enum Size { small, large(extra: Int64) }
public type Percent = refined Int64 where self >= 0 && self <= 100   // Percent(x) stops the program if false; .value reads x

/// The sum of the prices. `requires` is checked on entry, `ensures` on return.
public function total(items: List<Item>) -> Int64
effects { pure }
requires { all item in items { item.cents >= 0 } }
ensures { result == sum item in items { item.cents } }
{
    var running = 0                          // `var` is mutable, `let` is not
    for item in items { running += item.cents }
    return running
}

/// Doubles every price in place: an `inout` argument is written back on return,
/// and the call marks it: `double(inout items)`.
public function double(items: inout List<Item>) -> ()
effects { pure }
ensures { length(items) == length(old(items)) && all i in 0 .. length(items) { items[i].cents == old(items)[i].cents * 2 } }
{
    for i in 0 .. length(items) { items[i].cents *= 2 }
}

function label(size: Size) -> Text effects { pure } {
    return match size {                      // match must cover every variant; arms may have guards
        small => "S"
        large(extra) if extra > 10 => "XL"
        large(_) => "L"
    }
}

function tour() -> Bool effects { pure } {
    var xs: List<Int64> = []                 // [] and [:] need a declared type
    xs += [3, 4]                             // append a list; xs[0] = 5 replaces; get(xs, 9) is Option.none
    var pantry: Map<Text, Int64> = ["tea": 2]
    pantry["rice"] = 1                       // insert or replace; pantry["x"] for a missing key stops the program
    pantry = remove(pantry, "tea")           // maps keep insertion order; == ignores order
    let text = "n=" + to_text(length(xs))    // texts: +, ==, <, length, to_text; no slicing or splitting
    let n = match to_int("42") { some(v) => v, none => 0 }    // to_int gives Option<Int64>
    var i = 0
    while i < 3 decreases { 3 - i } { i += 1 }    // `while` needs `decreases`; `for x in xs`, `for (k, v) in m`, `for i in a .. b` do not
    let size = if n > 40 { Size.large(extra = 1) } else { Size.small }   // tuples: (n, true), pair.0
    return keys(pantry) == ["rice"] && text == "n=2" && label(size) == "L" && any x in xs { x == 4 } && count x in xs { x > 0 } == 2
}

test "totals add up" {
    var items = [Item { name = "a", cents = 2 }]
    double(inout items)
    total(items) == 4 && tour() && Percent(7).value == 7
}
```

Failure is an effect, `fails<E>`. Every call that can fail is written `try f(...)`: without `recover` the error propagates (the caller must declare it too). A `fails` block states failure: a guard line `ERROR when CONDITION` is checked on entry, in order, before the body (first true guard wins, the body does not run); a pattern line without `when` allows the body to fail with matching errors, and the body may fail with no others. When a call fails, its `inout` arguments are left unchanged. Defects (violated contracts, index out of range, missing map key, overflow, `panic`) are not failures: they stop the program and cannot be recovered.

```bone
module demo.bank

public enum BankError { frozen, short(missing: Int64) }
public record Account { balance: Int64, frozen: Bool }

public function withdraw(account: inout Account, amount: Int64) -> Int64
effects { fails<BankError> }
requires { amount > 0 }
ensures { account.balance == old(account.balance) - amount }
fails {
    BankError.frozen when account.frozen
    BankError.short(amount - account.balance) when account.balance < amount
}
{
    account.balance -= amount
    return account.balance
}

function twice(account: inout Account, amount: Int64) -> Int64
effects { fails<BankError> }
{
    if account.frozen { fail BankError.frozen }     // raise an error
    try withdraw(inout account, amount)               // propagates on failure
    return try withdraw(inout account, amount)
}

function outcome(balance: Int64) -> Text effects { pure } {
    var account = Account { balance = balance, frozen = false }
    return try twice(inout account, 30) recover {
        left: Int64 => "ok " + to_text(left)          // success arm: names the call's result type
        short(missing) => "short " + to_text(missing)
        other: BankError => "refused"                 // binds every error of that type not matched above
    }
}

test "recover" outcome(100) == "ok 40" && outcome(40) == "short 20"
```

Authority comes only from capabilities passed to the `@entry` function; a function's effect row must list each operation it may perform on which capability. `pure` means no effects. The host provides exactly two capabilities, declared in the prelude (do not declare them): `Console`, with `write(value: Text) -> ()` and effect `console.write`, and `Configuration`, with `read(key: Text) -> Option<Text>` and effect `configuration.read` (values come from `bone run --config=KEY=VALUE`). The entry function's other parameters are the program's inputs, read from the command line; a final `List<Text>` parameter takes all remaining arguments. An `Int64` result of the entry point is the exit status.

```bone
module demo.main

@entry
public function launch(console: capability Console, words: List<Text>) -> Int64
effects { console.write<console> }
{
    console.write("hello " + to_text(length(words)) + "\n")
    return 0
}
```

Tests: `test "label" EXPRESSION` (usually a block) passes when it is `true`; it fails when `false`, on a defect, or on an unhandled failure. Tests receive no capabilities. Traps:
- `recover` arms must cover every variant of each error type they mention, even ones the callee's `fails` block rules out; end with `other: E => ...` or a bare `E => ...`. A function returning `()` takes the success arm `() => ...`.
- In `recover`, `name: Type` and a bare `Type` must name a type that is in scope (`use` it).
- `try` binds to the call alone: `try f(x) == 5` compares the result. A call that cannot fail must not have `try`.
- A `[` at the start of a line begins a list literal, and a `(` at the start of a line continues the previous expression; keep index brackets and call parentheses on the same line.
- `if` used as a value needs `else`. Named arguments must be in declaration order. A payloadless variant inside another pattern is written `name()`.
- Separators: statements are separated by newlines; record fields, enum variants and arguments by commas; `match` and `recover` arms, effect-row entries, contract conditions and `fails` lines by a newline or a comma.
- Contracts, guards and quantifier bodies must be pure: no `try`, no assignment, no calls with `inout` arguments.
