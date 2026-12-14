The collections rules were written down only in doc comments: the
postconditions of `bucket_for`, `target_level`, `level_rank`, `late_fee` and
`run_dunning` said little more than their result types. This change states
those rules as postconditions so callers and reviewers can rely on them.
`bucket_for` now says which range of days each bucket covers (1-30, 31-60,
61-90 inclusive, over 90 after that), `target_level` gives the 1/15/45/75
day thresholds, and `level_rank` gives the rank of every level. `late_fee`
now promises no fee on a settled invoice or within the grace period, none
within `interval_days` of the last fee, and never more than the rate of the
balance or the minimum, whichever is larger. `run_dunning` now promises the
lowest number first among equally overdue reminders, that every reminder is
for an open invoice of the map that is not itself a late fee, with its days
overdue and balance as of today, and that the state holds the reminder's
level. Only contracts change: no body changes and no result changes.
