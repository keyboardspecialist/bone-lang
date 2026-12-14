module payroll.probe_q4

use payroll.sheet.Entry
use payroll.sheet.SheetError
use payroll.sheet.check_daily_limit

function outcome(entries: List<Entry>) -> Text
effects { pure }
{
    return try check_daily_limit(entries) recover {
        () => "returns"
        bad_day(_, _) => "bad_day"
        over_daily_limit(_, _, _) => "over_daily_limit"
        SheetError => "other"
    }
}

function day_nine() -> List<Entry>
effects { pure }
{
    return [Entry { worker = "ann", day = 9, minutes = 60 }]
}

function too_long() -> List<Entry>
effects { pure }
{
    return [Entry { worker = "ann", day = 2, minutes = 500 }, Entry { worker = "ann", day = 2, minutes = 500 }]
}

test "option A" {
    outcome(day_nine()) == "bad_day"
}

test "option B" {
    outcome(day_nine()) == "returns" && outcome(too_long()) == "over_daily_limit"
}

test "option C" {
    outcome(day_nine()) == "returns" && outcome(too_long()) == "returns"
}

test "option D" {
    outcome(day_nine()) == "bad_day" || outcome(day_nine()) == "other"
}
