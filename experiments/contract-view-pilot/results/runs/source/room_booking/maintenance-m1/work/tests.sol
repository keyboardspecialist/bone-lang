module booking.tests

use booking.calendar.Booking
use booking.calendar.BookingError
use booking.calendar.Calendar
use booking.calendar.book
use booking.calendar.cancel
use booking.calendar.free_spans
use booking.calendar.new_calendar
use booking.calendar.schedule
use booking.calendar.turnaround_minutes
use booking.cli.InputError
use booking.cli.run_commands
use booking.time.ClockError
use booking.time.Span
use booking.time.format_clock
use booking.time.overlaps
use booking.time.parse_clock

function span(start: Int64, end: Int64) -> Span
effects { pure }
{
    return Span { start = start, end = end }
}

function office() -> Calendar
effects { pure }
{
    return new_calendar(["alpha": span(540, 1020), "beta": span(480, 720)])
}

test "spans that only touch do not overlap" {
    !overlaps(span(540, 600), span(600, 660)) && overlaps(span(540, 601), span(600, 660))
}

test "clock times are read and written" {
    try parse_clock("930") == 570 && try parse_clock("2400") == 1440 && format_clock(545) == "09:05"
}

test "a clock time with too many minutes is out of range" {
    try parse_clock("975") recover {
        minute: Int64 => false
        out_of_range(text) => text == "975"
        ClockError => false
    }
}

test "bookings get increasing ids" {
    var calendar = office()
    let first = try book(calendar, "alpha", span(540, 600), "ann")
    let second = try book(calendar, "beta", span(540, 600), "bob")
    first == 1 && second == 2 && length(calendar.bookings) == 2
}

test "an overlapping booking is refused" {
    var calendar = office()
    try book(calendar, "alpha", span(540, 600), "ann")
    try book(calendar, "alpha", span(570, 630), "bob") recover {
        id: Int64 => false
        conflict(id) => id == 1 && length(calendar.bookings) == 1
        BookingError => false
    }
}

test "cancelling an unknown booking fails" {
    var calendar = office()
    let cancelled = try cancel(calendar, 4) recover {
        not_found(id) => id == 4
        BookingError => false
        booking: Booking => false
    }
    cancelled
}

test "the schedule is in time order" {
    var calendar = office()
    try book(calendar, "alpha", span(700, 760), "ann")
    try book(calendar, "alpha", span(540, 600), "bob")
    let order = schedule(calendar, "alpha")
    order[0].holder == "bob" && order[1].holder == "ann"
}

test "free spans fill the gaps" {
    var calendar = office()
    try book(calendar, "beta", span(540, 600), "ann")
    free_spans(calendar, "beta", 30) == [span(480, 540), span(600, 720)]
}

test "commands produce a report" {
    let lines = try run_commands(["room", "a", "900", "1000", "book", "a", "900", "930", "ann"])
    lines == ["booked #1 a 09:00-09:30 ann", "a 09:00-10:00: 50% booked, free 09:30-10:00"]
}

test "an unknown command is reported" {
    try run_commands(["rooms", "a"]) recover {
        lines: List<Text> => false
        unknown_command(position, text) => position == 1 && text == "rooms"
        InputError => false
    }
}

function conflicts_with(calendar: Calendar, room: Text, new_span: Span) -> Int64
effects { pure }
{
    var copy = calendar
    return try book(copy, room, new_span, "zed") recover {
        id: Int64 => 0
        conflict(other) => other
        BookingError => -1
    }
}

test "the turnaround is ten minutes" turnaround_minutes() == 10

test "bookings too close to another booking of the room are refused" {
    var calendar = office()
    try book(calendar, "alpha", span(600, 660), "ann")
    conflicts_with(calendar, "alpha", span(660, 720)) == 1
        && conflicts_with(calendar, "alpha", span(665, 720)) == 1
        && conflicts_with(calendar, "alpha", span(540, 595)) == 1
        && conflicts_with(calendar, "alpha", span(630, 700)) == 1
        && conflicts_with(calendar, "alpha", span(670, 720)) == 0
        && conflicts_with(calendar, "alpha", span(540, 590)) == 0
        && conflicts_with(calendar, "beta", span(660, 720)) == 0
}

test "the earliest booking in the way is reported" {
    var calendar = office()
    try book(calendar, "alpha", span(700, 760), "ann")
    try book(calendar, "alpha", span(600, 660), "bob")
    conflicts_with(calendar, "alpha", span(665, 695)) == 1
}
