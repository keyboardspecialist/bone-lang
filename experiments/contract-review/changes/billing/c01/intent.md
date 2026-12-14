A cleanup of the two longest bodies in `billing.money`. `allocate` handed out
its leftover cents in a `while` loop that rescanned every part once per cent
and marked the parts it had served with a remainder of -1; it now ranks each
part once with a new private helper, `leftover_rank` (larger remainder first,
the earlier part first on a tie), and gives one more cent to every part with a
weight whose rank is below the number of cents left over. `format_cents` built
the thousands groups and the sign in one interleaved loop; the grouping moves
into a new private helper, `group_thousands`, and the sign is decided once. No
result changes: every allocation and every formatted amount, negative ones
included, is the same as before, and the public contracts are the same.
