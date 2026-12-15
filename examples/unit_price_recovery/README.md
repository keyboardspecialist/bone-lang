# Unit-price recovery

This example validates a requested quantity before quoting a unit price.
From the repository root, using an existing `bone` executable:

```sh
bone run examples/unit_price_recovery -- 1000 4
bone run examples/unit_price_recovery -- 1000 0
bone run examples/unit_price_recovery -- 1000 -2
bone test examples/unit_price_recovery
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

The package's `main.bone` holds the entry point. Its `total` and `units`
parameters take the two program arguments, and it prints the result of `quote`
in `quantity.bone`.
