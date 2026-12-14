# Serve small orders first among equal priorities

When two orders have the same priority, `by_priority` must now put the order
that requests fewer units first, where an order's units are the sum of the
quantities of all its lines. Orders with the same priority and the same
number of units keep their input order. Orders with different priorities
are still ordered highest priority first.

Because `allocate` serves orders in the order `by_priority` returns, it then
serves the smaller of two equal-priority orders first.

Example: orders `a` (priority 1, 2 units), `b` (priority 2, 7 units), `c`
(priority 1, 1 unit), `d` (priority 2, 7 units) and `e` (priority 2, 3 units),
in that input order, are served in the order `e`, `b`, `d`, `c`, `a`.

Nothing else changes. Done means: the package checks, the existing visible
tests pass unchanged, and hidden tests of the behavior described above pass.
