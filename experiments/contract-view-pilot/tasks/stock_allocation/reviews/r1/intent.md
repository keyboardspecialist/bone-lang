Rewrite `fill_rate` with quantifiers instead of two nested loops, reusing
`allocated_units` for the allocated side. This is a clean-up only: `fill_rate`
must return exactly the same value as before for every input, and nothing
else may change.
