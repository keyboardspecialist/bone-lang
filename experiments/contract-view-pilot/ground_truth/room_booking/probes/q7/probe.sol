module booking.probe_q7

use booking.calendar.Booking
use booking.calendar.BookingError
use booking.calendar.book
use booking.calendar.cancel
use booking.calendar.new_calendar
use booking.time.Span

function probe_id() -> Int64
effects { pure }
{
    var calendar = new_calendar(["alpha": Span { start = 480, end = 1080 }])
    let id = try book(calendar, "alpha", Span { start = 540, end = 600 }, "ann") recover {
        id: Int64 => id
        BookingError => -1
    }
    try book(calendar, "alpha", Span { start = 660, end = 720 }, "bob") recover {
        id: Int64 => {}
        BookingError => {}
    }
    try cancel(calendar, 2) recover {
        Booking => {}
        BookingError => {}
    }
    return try book(calendar, "alpha", Span { start = 780, end = 840 }, "cy") recover {
        id: Int64 => id
        BookingError => -1
    }
}

test "option A" {
    probe_id() == 2
}

test "option B" {
    probe_id() == 3
}

test "option C" {
    probe_id() == 1
}

test "option D" {
    probe_id() == 0
}
