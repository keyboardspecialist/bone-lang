# Reject a number in place of a worker

A worker name that is a number, such as `480`, usually means a value is
missing from the arguments and everything after it is shifted.

1. Add a variant `number_as_worker(position: Int64, text: Text)` to the enum
   `SheetError` in module `payroll.sheet`.
2. `parse_entries` must fail with `SheetError.number_as_worker(position,
   text)` when the worker text of a triple is an integer as `to_int` reads
   it (for example `480`, `-5` or `007`; not `ann2` or the empty text).
   `position` counts arguments from 1, like the other errors, and `text` is
   the worker text.
3. The check that the number of arguments is a multiple of 3 still comes
   before everything else. Within each triple, the worker is checked first,
   then the day, then the minutes; triples are checked in order.
4. The command-line program must handle the new error like the others: it
   prints an error line (any wording) and returns 2.

Nothing else changes. Done means: the package checks, the existing visible
tests pass unchanged, and hidden tests of the behavior described above pass.
The hidden tests use exactly the names given here.
