module booking.probe_q4

use booking.calendar.Booking
use booking.calendar.BookingError
use booking.calendar.Calendar
use booking.calendar.book
use booking.calendar.cancel
use booking.calendar.new_calendar
use booking.time.Span

function probe_calendar() -> Calendar
effects { pure }
{
    var calendar = new_calendar(["alpha": Span { start = 540, end = 1020 }])
    try book(calendar, "alpha", Span { start = 540, end = 600 }, "ann") recover {
        id: Int64 => {}
        BookingError => {}
    }
    try book(calendar, "alpha", Span { start = 700, end = 760 }, "bob") recover {
        id: Int64 => {}
        BookingError => {}
    }
    return calendar
}

test "option A" {
    var calendar = probe_calendar()
    try cancel(calendar, 7) recover {
        booking: Booking => length(calendar.bookings) == 2
        BookingError => false
    }
}

// Holds only if the call stops with an index out of range.
test "option B" {
    var calendar = probe_calendar()
    try cancel(calendar, 7) recover {
        booking: Booking => false
        BookingError => false
    }
}

test "option C" {
    var calendar = probe_calendar()
    try cancel(calendar, 7) recover {
        booking: Booking => false
        not_found(id) => id == 7 && length(calendar.bookings) == 2
        BookingError => false
    }
}

// Holds only if the call stops with a postcondition violation.
test "option D" {
    var calendar = probe_calendar()
    try cancel(calendar, 7) recover {
        booking: Booking => false
        BookingError => false
    }
}
