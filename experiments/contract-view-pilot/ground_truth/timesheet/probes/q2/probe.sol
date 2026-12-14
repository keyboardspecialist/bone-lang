module payroll.probe_q2

use payroll.sheet.Entry
use payroll.sheet.SheetError
use payroll.sheet.parse_entries

function probe_outcome() -> Text
effects { pure }
{
    return try parse_entries(["ann", "1", "60", "bob", "2"]) recover {
        entries: List<Entry> => "entries " + to_text(length(entries))
        incomplete(count) => "incomplete " + to_text(count)
        bad_day(_, _) => "bad_day"
        SheetError => "other"
    }
}

test "option A" {
    probe_outcome() == "incomplete 5"
}

test "option B" {
    probe_outcome() == "entries 1"
}

test "option C" {
    probe_outcome() == "bad_day"
}

// Holds only if the call stops with an index out of range.
test "option D" {
    probe_outcome()
    false
}
