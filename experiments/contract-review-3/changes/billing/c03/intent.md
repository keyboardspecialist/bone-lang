Removes the hand-written insertion sorts and the bucket-by-bucket copies
that had spread over three modules. `open_invoices` and `statement` each
sorted invoices by due day with their own copy of the same loop; that loop
is now a public `sort_by_due` in `billing.invoices`, and both filter first
and sort after. `run_dunning`'s ordering of reminders (most overdue first,
then the lower number) moves into a private helper `insert_reminder` in
`billing.collections`. Two new functions in `billing.collections`,
`buckets` (the five buckets in report order) and `bucket_amount` (what a row
holds in a bucket), let `aging_line`, the aging line of a `statement` and
`aging_totals` walk the buckets instead of naming every field. No result
changes: every list keeps its order (ties included), every printed line is
the same character for character, and the public contracts are the same.
