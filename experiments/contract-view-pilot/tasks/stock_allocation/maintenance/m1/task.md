# Reject negative priorities

Orders must not have a negative priority.

1. Add a variant `negative_priority(id: Text, priority: Int64)` to the enum
   `OrderError` in module `allocation.plan`.
2. `validate` must fail with `OrderError.negative_priority(id, priority)`
   for an order whose priority is below 0, carrying that order's id and
   priority. A priority of 0 is allowed.
3. Orders are still checked one at a time, in input order, and the first
   problem found is reported. Within one order the checks now come in this
   order: duplicate id, negative priority, then the existing checks (no
   lines, quantities, an item named twice).
4. `allocate` must fail with the new error in the same way it fails with the
   other validation errors, without allocating anything.
5. The command-line program must handle the new error like the others: it
   prints an error line (any wording) and returns 2.

Nothing else changes. Done means: the package checks, the existing visible
tests pass unchanged, and hidden tests of the behavior described above pass.
The hidden tests use exactly the names given here.
