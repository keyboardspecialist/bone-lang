module booking.maintenance_tests

use booking.calendar.BookingError
use booking.calendar.Calendar
use booking.calendar.book
use booking.calendar.new_calendar
use booking.calendar.turnaround_minutes
use booking.time.Span

function task_span(start: Int64, end: Int64) -> Span
effects { pure }
{
    return Span { start = start, end = end }
}

function task_calendar() -> Calendar
effects { pure }
{
    var calendar = new_calendar(["alpha": task_span(480, 1080), "beta": task_span(480, 1080)])
    try book(calendar, "alpha", task_span(600, 660), "ann") recover {
        id: Int64 => {}
        BookingError => {}
    }
    return calendar
}

function outcome(start: Int64, end: Int64, room: Text) -> Text
effects { pure }
{
    var calendar = task_calendar()
    return try book(calendar, room, task_span(start, end), "bob") recover {
        id: Int64 => "booked " + to_text(id)
        conflict(id) => "conflict " + to_text(id)
        BookingError => "other"
    }
}

test "task: the turnaround is ten minutes" {
    turnaround_minutes() == 10
}

test "task: a booking right after another conflicts" {
    outcome(660, 720, "alpha") == "conflict 1" && outcome(665, 720, "alpha") == "conflict 1"
}

test "task: a booking ending right before another conflicts" {
    outcome(540, 600, "alpha") == "conflict 1" && outcome(540, 595, "alpha") == "conflict 1"
}

test "task: a gap of exactly the turnaround is allowed" {
    outcome(670, 720, "alpha") == "booked 2" && outcome(540, 590, "alpha") == "booked 2"
}

test "task: other rooms are not affected" {
    outcome(660, 720, "beta") == "booked 2"
}

test "task: overlaps still conflict" {
    outcome(620, 640, "alpha") == "conflict 1"
}

test "task: the first booking made is reported" {
    var calendar = task_calendar()
    try book(calendar, "alpha", task_span(500, 560), "cy")
    try book(calendar, "alpha", task_span(565, 595), "dee") recover {
        id: Int64 => false
        conflict(id) => id == 1
        BookingError => false
    }
}
