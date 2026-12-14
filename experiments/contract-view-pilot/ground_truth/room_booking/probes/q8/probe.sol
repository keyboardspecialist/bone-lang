module booking.probe_q8

use booking.calendar.BookingError
use booking.calendar.Calendar
use booking.calendar.book
use booking.calendar.new_calendar
use booking.calendar.utilization
use booking.time.Span

function probe_calendar() -> Calendar
effects { pure }
{
    var calendar = new_calendar(["alpha": Span { start = 540, end = 1020 }])
    try book(calendar, "alpha", Span { start = 600, end = 675 }, "ann") recover {
        id: Int64 => {}
        BookingError => {}
    }
    return calendar
}

test "option A" {
    utilization(probe_calendar(), "alpha") == 16
}

test "option B" {
    utilization(probe_calendar(), "alpha") == 15
}

test "option C" {
    utilization(probe_calendar(), "alpha") == 0
}

test "option D" {
    utilization(probe_calendar(), "alpha") == 100
}
