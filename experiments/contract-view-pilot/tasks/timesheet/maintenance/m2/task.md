# Daily overtime

Add daily overtime to `payslip`.

1. Add a public function `daily_overtime_threshold() -> Int64` with
   `effects { pure }` to module `payroll.pay`. It returns 600 (ten hours).
2. In `payslip`, a worker's minutes on one weekday (days 1 to 5) are added
   up over all their entries for that day. The minutes beyond
   `daily_overtime_threshold()` on that day are overtime.
3. The remaining weekday minutes are regular, except that regular minutes
   beyond `overtime_threshold()` (2400) in the week are overtime as well.
   So `regular_minutes` never exceeds `overtime_threshold()`.
4. Weekend minutes (days 6 and 7) are unchanged: they are never overtime.
   `regular_minutes + overtime_minutes + weekend_minutes` is still the
   worker's total.
5. Pay is computed as before from the three amounts: regular minutes at 100%,
   overtime at 150% and weekend minutes at 125% of the rate, each with
   `pay_for`, added up.

Examples at 1000 cents an hour: 700 minutes on day 1 and 600 on day 2 give
1200 regular and 100 overtime minutes, 22500 cents. 650 minutes on each of
days 1 to 5 give 250 minutes of daily overtime and 3000 remaining weekday
minutes, of which 600 are weekly overtime: 2400 regular and 850 overtime.

Any part of the package's contracts that the new rule makes false must be
corrected. Nothing else changes. Done means: the package checks, the
existing visible tests pass unchanged, and hidden tests of the behavior
described above pass. The hidden tests use exactly the names given here.
