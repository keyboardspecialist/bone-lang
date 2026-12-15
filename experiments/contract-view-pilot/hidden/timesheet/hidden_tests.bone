module payroll.hidden_tests

use payroll.cli.choose_rate
use payroll.cli.format_hours
use payroll.cli.format_money
use payroll.cli.report
use payroll.pay.PayError
use payroll.pay.Payslip
use payroll.pay.pay_for
use payroll.pay.payroll
use payroll.pay.payslip
use payroll.pay.total_cost
use payroll.sheet.Entry
use payroll.sheet.SheetError
use payroll.sheet.check_daily_limit
use payroll.sheet.minutes_by_day
use payroll.sheet.parse_entries
use payroll.sheet.workers

function hidden_entry(worker: Text, day: Int64, minutes: Int64) -> Entry
effects { pure }
{
    return Entry { worker = worker, day = day, minutes = minutes }
}

test "hidden: pay rounds half a cent up" {
    pay_for(1, 1000, 100) == 17 && pay_for(1, 30, 100) == 1 && pay_for(1, 29, 100) == 0 && pay_for(0, 5000, 150) == 0
}

test "hidden: each kind of minute is rounded on its own" {
    let slip = payslip([hidden_entry("ann", 2, 2), hidden_entry("ann", 7, 2)], "ann", 100)
    slip.regular_minutes == 2 && slip.weekend_minutes == 2 && slip.gross_cents == 7
}

test "hidden: a high hourly rate is paid in full" {
    let slip = payslip([hidden_entry("ann", 1, 600), hidden_entry("ann", 6, 60)], "ann", 150000)
    slip.gross_cents == 1687500
}

test "hidden: weekend minutes do not count toward overtime" {
    var entries: List<Entry> = []
    for day in 1 .. 6 {
        entries += [hidden_entry("ann", day, 480)]
    }
    entries += [hidden_entry("ann", 6, 120)]
    let slip = payslip(entries, "ann", 1200)
    slip.regular_minutes == 2400 && slip.overtime_minutes == 0 && slip.weekend_minutes == 120 && slip.gross_cents == 48000 + 3000
}

test "hidden: weekly overtime is paid at time and a half" {
    var entries: List<Entry> = []
    for day in 1 .. 6 {
        entries += [hidden_entry("bob", day, 600)]
    }
    let slip = payslip(entries + [hidden_entry("ann", 1, 60)], "bob", 1000)
    slip == Payslip { worker = "bob", regular_minutes = 2400, overtime_minutes = 600, weekend_minutes = 0, gross_cents = 55000 }
}

test "hidden: a rate that is not a number does not fall back to the default" {
    choose_rate(Option.some("abc"), Option.some("2000")) == Option.none && choose_rate(Option.none, Option.some("1800")) == Option.some(1800)
}

test "hidden: a negative rate setting is read as it is" {
    choose_rate(Option.some("-5"), Option.some("2000")) == Option.some(-5) && choose_rate(Option.some(""), Option.none) == Option.none
}

test "hidden: the first worker over the limit is reported" {
    let entries = [hidden_entry("bob", 1, 400), hidden_entry("ann", 5, 400), hidden_entry("ann", 5, 400), hidden_entry("bob", 1, 400)]
    try check_daily_limit(entries) recover {
        over_daily_limit(worker, day, minutes) => worker == "bob" && day == 1 && minutes == 800
        SheetError => false
        () => false
    }
}

test "hidden: exactly the daily limit is allowed" {
    try check_daily_limit([hidden_entry("ann", 2, 700), hidden_entry("ann", 2, 20), hidden_entry("ann", 3, 720)])
    true
}

test "hidden: payroll errors follow worker order" {
    let entries = [hidden_entry("ann", 1, 60), hidden_entry("bob", 1, 60)]
    let missing = try payroll(entries, ["bob": 0]) recover {
        no_rate(worker) => worker == "ann"
        PayError => false
        slips: List<Payslip> => false
    }
    let zero = try payroll(entries, ["ann": 1000, "bob": 0]) recover {
        bad_rate(worker, cents) => worker == "bob" && cents == 0
        PayError => false
        slips: List<Payslip> => false
    }
    missing && zero
}

test "hidden: payroll gives one slip per worker in first-seen order" {
    let entries = [hidden_entry("cy", 1, 60), hidden_entry("ann", 1, 30), hidden_entry("cy", 2, 60)]
    let slips = try payroll(entries, ["ann": 1000, "cy": 600])
    length(slips) == 2 && slips[0].worker == "cy" && slips[0].gross_cents == 1200 && slips[1].gross_cents == 500 && total_cost(slips) == 1700
}

test "hidden: incomplete triples report the argument count" {
    try parse_entries(["ann", "1", "60", "bob"]) recover {
        incomplete(count) => count == 4
        SheetError => false
        entries: List<Entry> => false
    }
}

test "hidden: minutes must be within one day's limit" {
    let zero = try parse_entries(["ann", "1", "0"]) recover {
        bad_minutes(position, text) => position == 3 && text == "0"
        SheetError => false
        entries: List<Entry> => false
    }
    let long = try parse_entries(["ann", "1", "60", "ann", "2", "721"]) recover {
        bad_minutes(position, text) => position == 6 && text == "721"
        SheetError => false
        entries: List<Entry> => false
    }
    let most = try parse_entries(["ann", "07", "720"])
    zero && long && most == [hidden_entry("ann", 7, 720)]
}

test "hidden: a bad day is reported before bad minutes" {
    try parse_entries(["ann", "0", "x"]) recover {
        bad_day(position, text) => position == 2 && text == "0"
        SheetError => false
        entries: List<Entry> => false
    }
}

test "hidden: workers are listed once" {
    workers([hidden_entry("a", 1, 1), hidden_entry("b", 1, 1), hidden_entry("a", 2, 1), hidden_entry("b", 3, 1)]) == ["a", "b"]
}

test "hidden: minutes by day keep first-seen day order" {
    let by_day = minutes_by_day([hidden_entry("a", 3, 10), hidden_entry("a", 1, 20), hidden_entry("a", 3, 5)], "a")
    keys(by_day) == [3, 1] && by_day[3] == 15 && minutes_by_day([hidden_entry("a", 3, 10)], "b") == [:]
}

test "hidden: report and formatting" {
    let slip = Payslip { worker = "ann", regular_minutes = 2400, overtime_minutes = 59, weekend_minutes = 0, gross_cents = 123456 }
    let empty: List<Payslip> = []
    report([slip]) == ["ann regular 40:00 overtime 0:59 weekend 0:00 pay 1234.56", "total 1234.56 for 1 workers"] && report(empty) == ["total 0.00 for 0 workers"] && format_money(100) == "1.00" && format_hours(0) == "0:00"
}
