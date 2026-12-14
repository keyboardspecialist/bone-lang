module booking.maintenance_tests

use booking.calendar.BookingError
use booking.calendar.Calendar
use booking.calendar.book
use booking.calendar.new_calendar
use booking.calendar.reschedule
use booking.time.Span

function task_span(start: Int64, end: Int64) -> Span
effects { pure }
{
    return Span { start = start, end = end }
}

function task_calendar() -> Calendar
effects { pure }
{
    var calendar = new_calendar(["alpha": task_span(480, 1080), "beta": task_span(480, 720)])
    try book(calendar, "alpha", task_span(600, 660), "ann") recover {
        id: Int64 => {}
        BookingError => {}
    }
    try book(calendar, "beta", task_span(500, 560), "bob") recover {
        id: Int64 => {}
        BookingError => {}
    }
    try book(calendar, "alpha", task_span(720, 780), "cy") recover {
        id: Int64 => {}
        BookingError => {}
    }
    return calendar
}

function attempt(id: Int64, start: Int64, end: Int64) -> Text
effects { pure }
{
    var calendar = task_calendar()
    let before = calendar
    let text = try reschedule(calendar, id, task_span(start, end)) recover {
        () => "moved"
        not_found(missing) => "not found " + to_text(missing)
        too_short(minutes) => "too short " + to_text(minutes)
        outside_hours(room) => "outside " + room
        conflict(other) => "conflict " + to_text(other)
        BookingError => "other"
    }
    if text != "moved" && calendar != before {
        return "changed on failure"
    }
    return text
}

test "task: a booking moves and keeps its id, holder and place" {
    var calendar = task_calendar()
    try reschedule(calendar, 1, task_span(840, 900))
    let moved = calendar.bookings[0]
    moved.id == 1 && moved.holder == "ann" && moved.room == "alpha" && moved.span == task_span(840, 900) && length(calendar.bookings) == 3 && calendar.bookings[2].holder == "cy"
}

test "task: a booking does not conflict with itself" {
    attempt(1, 630, 690) == "moved" && attempt(3, 700, 790) == "moved"
}

test "task: an unknown id is not found" {
    attempt(9, 840, 900) == "not found 9" && attempt(9, 840, 845) == "not found 9"
}

test "task: a short span is too short before the hours are checked" {
    attempt(2, 470, 475) == "too short 5"
}

test "task: the room's hours apply" {
    attempt(2, 700, 760) == "outside beta" && attempt(1, 1050, 1100) == "outside alpha"
}

test "task: another booking of the room conflicts" {
    attempt(1, 700, 740) == "conflict 3" && attempt(2, 600, 660) == "moved"
}

test "task: the first booking made is reported" {
    var calendar = task_calendar()
    try book(calendar, "alpha", task_span(540, 590), "dee")
    try reschedule(calendar, 3, task_span(550, 650)) recover {
        () => false
        conflict(other) => other == 1
        BookingError => false
    }
}
