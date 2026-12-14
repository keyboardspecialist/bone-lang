module payroll.probe_q8

use payroll.sheet.Entry
use payroll.sheet.SheetError
use payroll.sheet.check_daily_limit

function probe_outcome() -> Text
effects { pure }
{
    let entries = [
        Entry { worker = "bob", day = 1, minutes = 400 },
        Entry { worker = "ann", day = 5, minutes = 400 },
        Entry { worker = "ann", day = 5, minutes = 400 },
        Entry { worker = "bob", day = 1, minutes = 400 },
    ]
    return try check_daily_limit(entries) recover {
        () => "returns"
        over_daily_limit(worker, day, minutes) => worker + " " + to_text(day) + " " + to_text(minutes)
        SheetError => "other"
    }
}

test "option A" {
    probe_outcome() == "ann 5 800"
}

test "option B" {
    probe_outcome() == "ann 5 400"
}

test "option C" {
    probe_outcome() == "returns"
}

test "option D" {
    probe_outcome() == "bob 1 800"
}
