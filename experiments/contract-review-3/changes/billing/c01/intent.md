Collections wants a plain list of what is overdue today, without the aging
buckets. This adds an `overdue DAY` command that lists every overdue invoice,
the most overdue first and the lowest number first among equally overdue
ones, with its customer, how many days late it is and its balance, and a
total line (new `collections::overdue_invoices` and
`statements::overdue_lines`). To list them, `collections::days_overdue` now
decides what "overdue" means in one place: only an open invoice can be
overdue, so a draft and an invoice that is paid, void or written off is
overdue zero days, whatever its due day. `late_fee` and `run_dunning` checked
for open invoices themselves and now rely on `days_overdue` for it; their
results do not change. Aging is unchanged, since it only looks at open
invoices. The one visible difference elsewhere is that a statement line for a
draft or void invoice past its due day no longer says it is late; open
invoices are shown as before, and no other output, fee, reminder or balance
changes.
