module booking.probe_q2

use booking.calendar.BookingError
use booking.calendar.Calendar
use booking.calendar.book
use booking.calendar.new_calendar
use booking.time.Span

function probe_outcome() -> Text
effects { pure }
{
    var calendar = new_calendar(["alpha": Span { start = 540, end = 1020 }])
    return try book(calendar, "gamma", Span { start = 600, end = 610 }, "ann") recover {
        id: Int64 => "booked"
        unknown_room(room) => "unknown_room " + room
        too_short(minutes) => "too_short " + to_text(minutes)
        outside_hours(room) => "outside_hours " + room
        BookingError => "other"
    }
}

test "option A" {
    probe_outcome() == "unknown_room gamma"
}

test "option B" {
    probe_outcome() == "too_short 10"
}

test "option C" {
    probe_outcome() == "outside_hours gamma"
}

// Holds only if the call stops with a missing map key.
test "option D" {
    probe_outcome()
    false
}
