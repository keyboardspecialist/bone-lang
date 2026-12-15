module booking.hidden_tests

use booking.calendar.Booking
use booking.calendar.BookingError
use booking.calendar.Calendar
use booking.calendar.book
use booking.calendar.cancel
use booking.calendar.free_spans
use booking.calendar.new_calendar
use booking.calendar.schedule
use booking.calendar.utilization
use booking.cli.InputError
use booking.cli.run_commands
use booking.time.ClockError
use booking.time.Span
use booking.time.format_clock
use booking.time.format_span
use booking.time.parse_clock

function hidden_span(start: Int64, end: Int64) -> Span
effects { pure }
{
    return Span { start = start, end = end }
}

function hidden_office() -> Calendar
effects { pure }
{
    return new_calendar(["alpha": hidden_span(540, 1020), "beta": hidden_span(480, 720)])
}

function clock_error(text: Text) -> Text
effects { pure }
{
    return try parse_clock(text) recover {
        minute: Int64 => "ok " + to_text(minute)
        not_a_number(_) => "not a number"
        out_of_range(_) => "out of range"
    }
}

test "hidden: sixty minutes is not a minute of the hour" {
    clock_error("960") == "out of range" && clock_error("1360") == "out of range" && clock_error("959") == "ok 599"
}

test "hidden: clock times at the edges" {
    clock_error("0") == "ok 0" && clock_error("2401") == "out of range" && clock_error("2500") == "out of range" && clock_error("-30") == "out of range"
}

test "hidden: a leading zero is accepted and words are not numbers" {
    clock_error("0905") == "ok 545" && clock_error("nine") == "not a number" && clock_error("9:30") == "not a number"
}

test "hidden: clock formatting" {
    format_clock(0) == "00:00" && format_clock(1440) == "24:00" && format_span(hidden_span(65, 600)) == "01:05-10:00"
}

test "hidden: the earliest-made overlapping booking is reported" {
    var calendar = hidden_office()
    try book(calendar, "alpha", hidden_span(630, 690), "ann")
    try book(calendar, "alpha", hidden_span(540, 600), "bob")
    try book(calendar, "alpha", hidden_span(570, 660), "cy") recover {
        id: Int64 => false
        conflict(id) => id == 1
        BookingError => false
    }
}

test "hidden: ids are not reused after a cancellation" {
    var calendar = hidden_office()
    try book(calendar, "alpha", hidden_span(540, 600), "ann")
    try book(calendar, "alpha", hidden_span(660, 720), "bob")
    let removed = try cancel(calendar, 2)
    let third = try book(calendar, "beta", hidden_span(540, 600), "cy")
    removed.holder == "bob" && third == 3 && length(calendar.bookings) == 2
}

test "hidden: an unknown room is reported before a short span" {
    var calendar = hidden_office()
    try book(calendar, "gamma", hidden_span(540, 545), "ann") recover {
        id: Int64 => false
        unknown_room(room) => room == "gamma"
        BookingError => false
    }
}

test "hidden: a short span is reported before the hours" {
    var calendar = hidden_office()
    try book(calendar, "beta", hidden_span(1000, 1010), "ann") recover {
        id: Int64 => false
        too_short(minutes) => minutes == 10
        BookingError => false
    }
}

test "hidden: a booking past closing time is outside the hours" {
    var calendar = hidden_office()
    try book(calendar, "beta", hidden_span(690, 750), "ann") recover {
        id: Int64 => false
        outside_hours(room) => room == "beta"
        BookingError => false
    }
}

test "hidden: the same span in another room does not conflict" {
    var calendar = hidden_office()
    let first = try book(calendar, "alpha", hidden_span(540, 600), "ann")
    let second = try book(calendar, "beta", hidden_span(540, 600), "bob")
    first == 1 && second == 2 && length(schedule(calendar, "alpha")) == 1
}

test "hidden: cancelling keeps the other bookings in order" {
    var calendar = hidden_office()
    try book(calendar, "alpha", hidden_span(540, 600), "ann")
    try book(calendar, "alpha", hidden_span(700, 760), "bob")
    try book(calendar, "alpha", hidden_span(800, 860), "cy")
    let removed = try cancel(calendar, 2)
    removed.id == 2 && calendar.bookings[0].holder == "ann" && calendar.bookings[1].holder == "cy"
}

test "hidden: utilization rounds to the nearest percent" {
    var calendar = hidden_office()
    try book(calendar, "alpha", hidden_span(540, 615), "ann")
    utilization(calendar, "alpha") == 16 && utilization(calendar, "beta") == 0
}

test "hidden: utilization of a full room" {
    var calendar = hidden_office()
    try book(calendar, "beta", hidden_span(480, 720), "ann")
    utilization(calendar, "beta") == 100 && free_spans(calendar, "beta", 15) == []
}

test "hidden: gaps shorter than asked are left out" {
    var calendar = hidden_office()
    try book(calendar, "alpha", hidden_span(560, 600), "ann")
    try book(calendar, "alpha", hidden_span(900, 1000), "bob")
    free_spans(calendar, "alpha", 30) == [hidden_span(600, 900)] && free_spans(calendar, "alpha", 20) == [hidden_span(540, 560), hidden_span(600, 900), hidden_span(1000, 1020)]
}

test "hidden: a refused booking is reported and the run goes on" {
    let lines = try run_commands(["room", "a", "900", "1000", "book", "a", "900", "910", "ann", "book", "a", "920", "1000", "bob"])
    lines == ["rejected a 09:00-09:10 ann: shorter than 15 minutes", "booked #1 a 09:20-10:00 bob", "a 09:00-10:00: 67% booked, free"]
}

test "hidden: a room given twice keeps its first place and its last hours" {
    let lines = try run_commands(["room", "a", "900", "1000", "room", "b", "800", "900", "room", "a", "1000", "1100"])
    lines == ["a 10:00-11:00: 0% booked, free 10:00-11:00", "b 08:00-09:00: 0% booked, free 08:00-09:00"]
}

test "hidden: cancel commands" {
    let lines = try run_commands(["room", "a", "900", "1000", "book", "a", "900", "930", "ann", "cancel", "1", "cancel", "1"])
    lines == ["booked #1 a 09:00-09:30 ann", "cancelled #1", "rejected cancel #1: no such booking", "a 09:00-10:00: 0% booked, free 09:00-10:00"]
}

test "hidden: input errors carry their positions" {
    let missing = try run_commands(["room", "a", "900", "1000", "book", "a", "900", "930"]) recover {
        missing_value(position) => position == 9
        InputError => false
        lines: List<Text> => false
    }
    let backwards = try run_commands(["room", "a", "1000", "900"]) recover {
        bad_span(position) => position == 3
        InputError => false
        lines: List<Text> => false
    }
    let id = try run_commands(["cancel", "first"]) recover {
        bad_id(position, text) => position == 2 && text == "first"
        InputError => false
        lines: List<Text> => false
    }
    let clock = try run_commands(["room", "a", "9am", "1000"]) recover {
        bad_clock(position, text) => position == 3 && text == "9am"
        InputError => false
        lines: List<Text> => false
    }
    missing && backwards && id && clock
}
