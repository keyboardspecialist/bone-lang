module booking.probe_q6

use booking.calendar.BookingError
use booking.calendar.book
use booking.calendar.new_calendar
use booking.time.Span

function probe_outcome() -> Text
effects { pure }
{
    var calendar = new_calendar(["alpha": Span { start = 480, end = 1080 }])
    try book(calendar, "alpha", Span { start = 630, end = 690 }, "ann") recover {
        id: Int64 => {}
        BookingError => {}
    }
    try book(calendar, "alpha", Span { start = 540, end = 600 }, "bob") recover {
        id: Int64 => {}
        BookingError => {}
    }
    return try book(calendar, "alpha", Span { start = 570, end = 660 }, "cy") recover {
        id: Int64 => "booked"
        conflict(id) => "conflict " + to_text(id)
        outside_hours(_) => "outside_hours"
        BookingError => "other"
    }
}

test "option A" {
    probe_outcome() == "conflict 2"
}

test "option B" {
    probe_outcome() == "booked"
}

test "option C" {
    probe_outcome() == "outside_hours"
}

test "option D" {
    probe_outcome() == "conflict 1"
}
