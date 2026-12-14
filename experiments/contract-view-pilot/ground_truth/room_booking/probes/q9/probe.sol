module booking.probe_q9

use booking.time.ClockError
use booking.time.parse_clock

function probe_outcome() -> Text
effects { pure }
{
    return try parse_clock("0905") recover {
        minute: Int64 => "returns " + to_text(minute)
        not_a_number(_) => "not_a_number"
        out_of_range(_) => "out_of_range"
    }
}

test "option A" {
    probe_outcome() == "returns 905"
}

test "option B" {
    probe_outcome() == "not_a_number"
}

test "option C" {
    probe_outcome() == "returns 545"
}

test "option D" {
    probe_outcome() == "out_of_range"
}
