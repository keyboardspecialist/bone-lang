module booking.tests

use booking.calendar.Booking
use booking.calendar.BookingError
use booking.calendar.Calendar
use booking.calendar.book
use booking.calendar.cancel
use booking.calendar.free_spans
use booking.calendar.new_calendar
use booking.calendar.reschedule
use booking.calendar.schedule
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

test "a booking moves within its room" {
    var calendar = office()
    try book(calendar, "alpha", span(540, 600), "ann")
    try book(calendar, "alpha", span(600, 660), "bob")
    try reschedule(calendar, 1, span(560, 600))
    try reschedule(calendar, 2, span(620, 700))
    calendar.bookings[0].span == span(560, 600) && calendar.bookings[0].holder == "ann" && calendar.bookings[1].id == 2 && calendar.bookings[1].span == span(620, 700)
}

function move_error(calendar: Calendar, id: Int64, moved: Span) -> Text
effects { pure }
requires { moved.start >= 0 && moved.start < moved.end && moved.end <= 1440 }
{
    var copy = calendar
    return try reschedule(copy, id, moved) recover {
        () => "ok"
        not_found(n) => "not_found " + to_text(n)
        too_short(m) => "too_short " + to_text(m)
        outside_hours(room) => "outside_hours " + room
        conflict(n) => "conflict " + to_text(n)
        BookingError => "other"
    }
}

test "rescheduling failures come in order" {
    var calendar = office()
    try book(calendar, "alpha", span(540, 600), "ann")
    try book(calendar, "alpha", span(700, 760), "bob")
    try book(calendar, "alpha", span(800, 860), "cat")
    try book(calendar, "beta", span(540, 600), "dan")
    move_error(calendar, 9, span(0, 5)) == "not_found 9"
        && move_error(calendar, 1, span(0, 5)) == "too_short 5"
        && move_error(calendar, 4, span(700, 760)) == "outside_hours beta"
        && move_error(calendar, 1, span(750, 820)) == "conflict 2"
        && move_error(calendar, 4, span(560, 620)) == "ok"
}

test "a failed reschedule leaves the calendar unchanged" {
    var calendar = office()
    try book(calendar, "alpha", span(540, 600), "ann")
    try book(calendar, "alpha", span(700, 760), "bob")
    let before = calendar
    let refused = try reschedule(calendar, 1, span(730, 800)) recover {
        () => false
        conflict(n) => n == 2
        BookingError => false
    }
    refused && calendar == before
}
