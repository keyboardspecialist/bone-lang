# Leave time between bookings

Rooms need cleaning between bookings.

1. Add a public function `turnaround_minutes() -> Int64` with
   `effects { pure }` to module `booking.calendar`. It returns 10.
2. `book` must refuse a booking of a room that starts less than
   `turnaround_minutes()` after another booking of the same room ends, or
   ends less than `turnaround_minutes()` before another booking of the same
   room starts. It fails with `BookingError.conflict(id)`, exactly as it
   already does for an overlap, with the id of the other booking. When
   several bookings are in the way, it reports the one that was made first,
   as it does today.
3. A gap of exactly `turnaround_minutes()` is allowed. Bookings of other
   rooms are not affected. Overlaps are still refused.

For example, with a booking of room `alpha` from 10:00 to 11:00, new bookings
of `alpha` from 11:00, 11:05 or ending at 9:55 conflict with it, while ones
from 11:10 or ending at 9:50 do not.

Nothing else changes: `overlaps`, `free_spans` and the other functions keep
their behavior. Done means: the package checks, the existing visible tests
pass unchanged, and hidden tests of the behavior described above pass. The
hidden tests use exactly the names given here.
