module payroll.maintenance_tests

use payroll.sheet.Entry
use payroll.sheet.SheetError
use payroll.sheet.parse_entries

function parsed(words: List<Text>) -> Text
effects { pure }
{
    return try parse_entries(words) recover {
        entries: List<Entry> => "ok " + to_text(length(entries))
        number_as_worker(position, text) => "number " + to_text(position) + " " + text
        incomplete(count) => "incomplete " + to_text(count)
        bad_day(position, _) => "day " + to_text(position)
        bad_minutes(position, _) => "minutes " + to_text(position)
        SheetError => "other"
    }
}

test "task: a number as the worker is rejected" {
    parsed(["480", "1", "60"]) == "number 1 480"
}

test "task: positions count from one across triples" {
    parsed(["ann", "1", "60", "-5", "2", "30"]) == "number 4 -5"
}

test "task: the worker is checked before the day and minutes" {
    parsed(["7", "x", "y"]) == "number 1 7" && parsed(["ann", "x", "60", "12", "1", "60"]) == "day 2"
}

test "task: the argument count is still checked first" {
    parsed(["1", "2"]) == "incomplete 2"
}

test "task: names that merely contain digits are workers" {
    parsed(["ann2", "1", "60", "007a", "2", "30", "", "3", "15"]) == "ok 3"
}
