module payroll.sheet

/// One stretch of work: who, on which day of the week (1 is Monday, 7 is
/// Sunday), and for how many minutes.
public record Entry {
    worker: Text,
    day: Int64,
    minutes: Int64,
}

/// Why a list of arguments is not a timesheet. Positions count arguments
/// from 1.
public enum SheetError {
    incomplete(count: Int64),
    bad_day(position: Int64, text: Text),
    bad_minutes(position: Int64, text: Text),
    over_daily_limit(worker: Text, day: Int64, minutes: Int64),
}

/// The most minutes one worker may log on one day.
public function daily_limit() -> Int64
effects { pure }
ensures { result > 0 }
{
    return 720
}

/// The day text names: 1 to 7, or `mon` to `sun`.
function day_number(text: Text) -> Option<Int64>
effects { pure }
{
    let names = ["mon", "tue", "wed", "thu", "fri", "sat", "sun"]
    for index in 0 .. 7 {
        if names[index] == text {
            return Option.some(index + 1)
        }
    }
    return match to_int(text) {
        some(value) if value >= 1 && value <= 7 => Option.some(value)
        _ => Option.none
    }
}

/// Reads `WORKER DAY MINUTES` triples, as in `ann 1 480 bob sat 90`. A day
/// is 1 to 7, or its name from `mon` to `sun`, and the minutes of one entry
/// are 1 to daily_limit().
public function parse_entries(words: List<Text>) -> List<Entry>
effects { fails<SheetError> }
ensures {
    length(result) * 3 == length(words)
    all entry in result { entry.day >= 1 && entry.day <= 7 && entry.minutes > 0 }
}
fails {
    SheetError.incomplete(length(words)) when length(words) % 3 != 0
    bad_day(_, _)
    bad_minutes(_, _)
}
{
    var entries: List<Entry> = []
    for triple in 0 .. length(words) / 3 {
        let at = triple * 3
        let day = match day_number(words[at + 1]) {
            some(value) => value
            none => {
                fail SheetError.bad_day(at + 2, words[at + 1])
            }
        }
        let minutes = match to_int(words[at + 2]) {
            some(value) if value >= 1 && value <= daily_limit() => value
            _ => {
                fail SheetError.bad_minutes(at + 3, words[at + 2])
            }
        }
        entries += [Entry { worker = words[at], day = day, minutes = minutes }]
    }
    return entries
}

/// The workers in the order they first appear.
public function workers(entries: List<Entry>) -> List<Text>
effects { pure }
ensures { all entry in entries { any worker in result { worker == entry.worker } } }
{
    var found: List<Text> = []
    for entry in entries {
        if !any worker in found { worker == entry.worker } {
            found += [entry.worker]
        }
    }
    return found
}

/// worker's minutes on each day they worked, in the order the days first
/// appear.
public function minutes_by_day(entries: List<Entry>, worker: Text) -> Map<Int64, Int64>
effects { pure }
ensures { sum (_, minutes) in result { minutes } == sum entry in entries { if entry.worker == worker { entry.minutes } else { 0 } } }
{
    var by_day: Map<Int64, Int64> = [:]
    for entry in entries {
        if entry.worker == worker {
            by_day[entry.day] = match get(by_day, entry.day) {
                some(minutes) => minutes + entry.minutes
                none => entry.minutes
            }
        }
    }
    return by_day
}

/// Checks that no worker logs more than daily_limit() minutes on one day.
public function check_daily_limit(entries: List<Entry>) -> ()
effects { fails<SheetError> }
fails { over_daily_limit(_, _, _) }
{
    for worker in workers(entries) {
        for (day, minutes) in minutes_by_day(entries, worker) {
            if minutes > daily_limit() {
                fail SheetError.over_daily_limit(worker, day, minutes)
            }
        }
    }
}
