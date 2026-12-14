# Unit-price recovery

This example validates a requested quantity before quoting a unit price.
From the repository root, using an existing `sol` executable:

```sh
sol run --i64=1000 --i64=4 examples/unit_price_recovery
sol run --i64=1000 --i64=0 examples/unit_price_recovery
sol run --i64=1000 --i64=-2 examples/unit_price_recovery
sol test examples/unit_price_recovery/quantity.sol
```

The runs print `250`, `100`, and `100`, respectively. A positive requested
quantity is used for the quote. Zero and negative requests are rejected with
`QuantityError.nonpositive`; instead of treating them as valid, the quote uses
a **separate standard ten-unit pack**.

`validate_units` returns `PositiveUnits` and declares `fails<QuantityError>`:
its `fails` clause line `QuantityError.nonpositive when !accepts(units)` is a
guard, so the function fails with that error on entry, before its body runs,
exactly when the predicate rejects the quantity, instead of returning a
wrapped error. `quote` marks the call with `try` and recovers from
`nonpositive` by returning the standard-pack quote. The authored tests check a
`PositiveUnits(4)` result and that zero and negative quantities reach the
`nonpositive` arm. On success the predicate is evaluated twice: once on entry
for the guard, and again by the refined-type constructor. The quote retains
the original copied input for division; it does not extract a backing value
from the refinement. Only a false predicate produces the typed error:
`recover` does not catch panics, arithmetic faults, or refinement-constructor
failures.

The package's `main.sol` supplies the scalar entrypoint and forwards to
`quote` in `quantity.sol`. Test the entry-free file as shown above; testing
the whole package does not admit this scalar entrypoint.
