module booking.probe_q3

use booking.calendar.BookingError
use booking.calendar.book
use booking.calendar.new_calendar
use booking.time.Span

function probe_outcome() -> Text
effects { pure }
{
    var calendar = new_calendar(["alpha": Span { start = 540, end = 1020 }])
    return try book(calendar, "alpha", Span { start = 990, end = 1050 }, "ann") recover {
        id: Int64 => "booked"
        outside_hours(room) => "outside_hours " + room
        conflict(id) => "conflict " + to_text(id)
        BookingError => "other"
    }
}

test "option A" {
    probe_outcome() == "booked"
}

test "option B" {
    probe_outcome() == "outside_hours alpha"
}

test "option C" {
    probe_outcome() == "conflict 0"
}

// Holds only if the call stops with a precondition violation.
test "option D" {
    probe_outcome()
    false
}
