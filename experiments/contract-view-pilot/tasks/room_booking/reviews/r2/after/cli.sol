module booking.cli

use booking.calendar.Booking
use booking.calendar.BookingError
use booking.calendar.Calendar
use booking.calendar.book
use booking.calendar.cancel
use booking.calendar.free_spans
use booking.calendar.new_calendar
use booking.calendar.shortest_booking
use booking.calendar.utilization
use booking.time.ClockError
use booking.time.Span
use booking.time.format_span
use booking.time.parse_clock
use booking.time.valid_span

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Arguments {
    function count() -> Int64 effects { process.arguments.count<Self> }
    function get(index: Int64) -> Option<Text> effects { process.arguments.get<Self> }
}

/// Why the arguments are not a list of commands. Positions count arguments
/// from 1.
public enum InputError {
    unknown_command(position: Int64, text: Text),
    missing_value(position: Int64),
    bad_clock(position: Int64, text: Text),
    bad_span(position: Int64),
    bad_id(position: Int64, text: Text),
}

/// The word at index, or missing_value.
function word_at(words: List<Text>, index: Int64) -> Text
effects { fails<InputError> }
{
    return match get(words, index) {
        some(word) => word
        none => {
            fail InputError.missing_value(index + 1)
        }
    }
}

/// The span given by the clock times at index and index + 1.
function span_at(words: List<Text>, index: Int64) -> Span
effects { fails<InputError> }
{
    var bounds: List<Int64> = []
    for offset in 0 .. 2 {
        let text = try word_at(words, index + offset)
        let minute = try parse_clock(text) recover {
            ClockError => {
                fail InputError.bad_clock(index + offset + 1, text)
            }
        }
        bounds += [minute]
    }
    let span = Span { start = bounds[0], end = bounds[1] }
    if !valid_span(span) {
        fail InputError.bad_span(index + 1)
    }
    return span
}

/// Why a booking or cancellation was refused, for the report.
function reason(error: BookingError) -> Text
effects { pure }
{
    return match error {
        unknown_room(_) => "no such room"
        too_short(_) => "shorter than " + to_text(shortest_booking()) + " minutes"
        outside_hours(_) => "outside opening hours"
        conflict(id) => "conflicts with #" + to_text(id)
        not_found(_) => "no such booking"
    }
}

/// Runs the commands `room NAME OPEN CLOSE`, `book ROOM START END HOLDER`
/// and `cancel ID` in order, with clock times written as in `930`. Returns a
/// line for each booking and cancellation, then a summary line for each room.
public function run_commands(words: List<Text>) -> List<Text>
effects { fails<InputError> }
fails {
    unknown_command(_, _)
    missing_value(_)
    bad_clock(_, _)
    bad_span(_)
    bad_id(_, _)
}
{
    var calendar = new_calendar([:])
    var lines: List<Text> = []
    var index = 0
    while index < length(words) decreases { length(words) - index } {
        let command = words[index]
        if command == "room" {
            let name = try word_at(words, index + 1)
            calendar.hours[name] = try span_at(words, index + 2)
            index += 4
        } else if command == "book" {
            let room = try word_at(words, index + 1)
            let span = try span_at(words, index + 2)
            let holder = try word_at(words, index + 4)
            let what = room + " " + format_span(span) + " " + holder
            let outcome = try book(calendar, room, span, holder) recover {
                id: Int64 => "booked #" + to_text(id) + " " + what
                error: BookingError => "rejected " + what + ": " + reason(error)
            }
            lines += [outcome]
            index += 5
        } else if command == "cancel" {
            let text = try word_at(words, index + 1)
            let id = match to_int(text) {
                some(number) => number
                none => {
                    fail InputError.bad_id(index + 2, text)
                }
            }
            let outcome = try cancel(calendar, id) recover {
                Booking => "cancelled #" + text
                error: BookingError => "rejected cancel #" + text + ": " + reason(error)
            }
            lines += [outcome]
            index += 2
        } else {
            fail InputError.unknown_command(index + 1, command)
        }
    }
    for (room, hours) in calendar.hours {
        let percent = try utilization(calendar, room) recover {
            BookingError => 0
        }
        var line = room + " " + format_span(hours) + ": " + to_text(percent) + "% booked, free"
        for span in free_spans(calendar, room, 30) {
            line += " " + format_span(span)
        }
        lines += [line]
    }
    return lines
}

/// Runs the commands given as arguments and prints the report. Returns 0, or
/// 2 when the arguments are not a list of commands.
@entry
public function launch(console: capability Console, arguments: capability Arguments) -> Int64
effects {
    console.write<console>
    process.arguments.count<arguments>
    process.arguments.get<arguments>
}
{
    var words: List<Text> = []
    for index in 0 .. arguments.count() {
        match arguments.get(index) {
            some(text) => { words += [text] }
            none => {}
        }
    }
    let lines = try run_commands(words) recover {
        error: InputError => {
            console.write("error: the arguments are not a list of commands, see argument " + to_text(position(error)) + "\n")
            return 2
        }
    }
    for line in lines {
        console.write(line + "\n")
    }
    return 0
}

/// The argument an input error is about.
function position(error: InputError) -> Int64
effects { pure }
{
    return match error {
        unknown_command(at, _) => at
        missing_value(at) => at
        bad_clock(at, _) => at
        bad_span(at) => at
        bad_id(at, _) => at
    }
}
