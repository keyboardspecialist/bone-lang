Build `payslip` on `minutes_by_day` instead of walking the entries itself,
so that the two cannot disagree about which minutes belong to a worker, and
compute the regular minutes with an `if` expression. Payslips must not
change.
