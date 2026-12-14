# Move a booking

Add to module `booking.calendar` a public function

```
reschedule(calendar: inout Calendar, id: Int64, span: Span) -> ()
```

with `effects { fails<BookingError> }` and the precondition
`valid_span(span)`. It moves the booking with the given id to `span`, in the
same room. The booking keeps its id, its holder and its position in
`calendar.bookings`; no other booking changes.

It fails, leaving the calendar unchanged, with the first of these that
applies, checked in this order:

1. `BookingError.not_found(id)` when no booking has that id;
2. `BookingError.too_short(minutes)` when `span` is shorter than
   `shortest_booking()` minutes, with the length of `span`;
3. `BookingError.outside_hours(room)` when `span` does not lie within the
   opening hours of the booking's room;
4. `BookingError.conflict(other)` when `span` overlaps another booking of the
   same room, with that booking's id (the first such booking in the order
   bookings were made). The booking being moved never conflicts with itself.

Nothing else changes. Done means: the package checks, the existing visible
tests pass unchanged, and hidden tests of the behavior described above pass.
The hidden tests use exactly the names given here.
