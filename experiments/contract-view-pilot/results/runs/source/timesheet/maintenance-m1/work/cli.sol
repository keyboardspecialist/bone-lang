module payroll.cli

use payroll.pay.PayError
use payroll.pay.Payslip
use payroll.pay.payroll
use payroll.pay.total_cost
use payroll.sheet.SheetError
use payroll.sheet.check_daily_limit
use payroll.sheet.parse_entries
use payroll.sheet.workers

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Arguments {
    function count() -> Int64 effects { process.arguments.count<Self> }
    function get(index: Int64) -> Option<Text> effects { process.arguments.get<Self> }
}

capability Configuration {
    function read(key: Text) -> Option<Text> effects { configuration.read<Self> }
}

/// cents as a decimal amount, `1234.05`.
public function format_money(cents: Int64) -> Text
effects { pure }
requires { cents >= 0 }
{
    let rest = cents % 100
    if rest < 10 {
        return to_text(cents / 100) + ".0" + to_text(rest)
    }
    return to_text(cents / 100) + "." + to_text(rest)
}

/// minutes as hours and minutes, `41:05`.
public function format_hours(minutes: Int64) -> Text
effects { pure }
requires { minutes >= 0 }
{
    let rest = minutes % 60
    if rest < 10 {
        return to_text(minutes / 60) + ":0" + to_text(rest)
    }
    return to_text(minutes / 60) + ":" + to_text(rest)
}

/// The hourly rate in cents a worker is paid: their own setting when there
/// is one, else the default setting. none when neither is set or the one
/// that applies is not a whole number.
public function choose_rate(own: Option<Text>, default: Option<Text>) -> Option<Int64>
effects { pure }
{
    let text = match own {
        some(value) => value
        none => match default {
            some(value) => value
            none => {
                return Option.none
            }
        }
    }
    return to_int(text)
}

/// The report: a line per payslip, then the total.
public function report(slips: List<Payslip>) -> List<Text>
effects { pure }
requires { all slip in slips { slip.gross_cents >= 0 } }
ensures { length(result) == length(slips) + 1 }
{
    var lines: List<Text> = []
    for slip in slips {
        var line = slip.worker + " regular " + format_hours(slip.regular_minutes)
        line += " overtime " + format_hours(slip.overtime_minutes)
        line += " weekend " + format_hours(slip.weekend_minutes)
        lines += [line + " pay " + format_money(slip.gross_cents)]
    }
    return lines + ["total " + format_money(total_cost(slips)) + " for " + to_text(length(slips)) + " workers"]
}

/// What to print for a timesheet that cannot be paid.
function explain(error: SheetError) -> Text
effects { pure }
{
    return match error {
        incomplete(count) => "expected worker, day and minutes triples, but got " + to_text(count) + " arguments"
        bad_day(position, text) => "argument " + to_text(position) + " should be a day from 1 to 7, not " + text
        bad_minutes(position, text) => "argument " + to_text(position) + " should be a number of minutes, not " + text
        over_daily_limit(worker, day, minutes) => worker + " logged " + to_text(minutes) + " minutes on day " + to_text(day)
        number_as_worker(position, text) => "argument " + to_text(position) + " should be a worker, not the number " + text
    }
}

/// Prints the payroll for the timesheet given as arguments. Each worker's
/// hourly rate in cents comes from the setting `rate.WORKER`, or else from
/// `rate`. Returns 0, or 2 when the timesheet or the rates are not valid.
@entry
public function launch(
    console: capability Console,
    arguments: capability Arguments,
    configuration: capability Configuration,
) -> Int64
effects {
    console.write<console>
    process.arguments.count<arguments>
    process.arguments.get<arguments>
    configuration.read<configuration>
}
{
    var words: List<Text> = []
    for index in 0 .. arguments.count() {
        match arguments.get(index) {
            some(text) => { words += [text] }
            none => {}
        }
    }
    let entries = try parse_entries(words) recover {
        error: SheetError => {
            console.write("error: " + explain(error) + "\n")
            return 2
        }
    }
    try check_daily_limit(entries) recover {
        error: SheetError => {
            console.write("error: " + explain(error) + "\n")
            return 2
        }
    }
    var rates: Map<Text, Int64> = [:]
    for worker in workers(entries) {
        match choose_rate(configuration.read("rate." + worker), configuration.read("rate")) {
            some(cents) => { rates[worker] = cents }
            none => {}
        }
    }
    let slips = try payroll(entries, rates) recover {
        no_rate(worker) => {
            console.write("error: no hourly rate for " + worker + "\n")
            return 2
        }
        bad_rate(worker, cents) => {
            console.write("error: the hourly rate for " + worker + " is " + to_text(cents) + "\n")
            return 2
        }
    }
    for line in report(slips) {
        console.write(line + "\n")
    }
    return 0
}
