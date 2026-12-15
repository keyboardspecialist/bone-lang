module payroll.tests

use payroll.cli.choose_rate
use payroll.cli.format_hours
use payroll.cli.format_money
use payroll.cli.report
use payroll.pay.PayError
use payroll.pay.daily_overtime_threshold
use payroll.pay.Payslip
use payroll.pay.pay_for
use payroll.pay.payroll
use payroll.pay.payslip
use payroll.sheet.Entry
use payroll.sheet.SheetError
use payroll.sheet.check_daily_limit
use payroll.sheet.minutes_by_day
use payroll.sheet.parse_entries
use payroll.sheet.workers

function entry(worker: Text, day: Int64, minutes: Int64) -> Entry
effects { pure }
{
    return Entry { worker = worker, day = day, minutes = minutes }
}

test "triples become entries" {
    let entries = try parse_entries(["ann", "1", "480", "bob", "6", "90"])
    entries == [entry("ann", 1, 480), entry("bob", 6, 90)]
}

test "a day outside the week is reported" {
    try parse_entries(["ann", "8", "60"]) recover {
        entries: List<Entry> => false
        bad_day(position, text) => position == 2 && text == "8"
        SheetError => false
    }
}

test "workers keep first-seen order" {
    workers([entry("bob", 1, 60), entry("ann", 2, 60), entry("bob", 3, 60)]) == ["bob", "ann"]
}

test "minutes add up per day" {
    minutes_by_day([entry("ann", 2, 60), entry("bob", 2, 30), entry("ann", 2, 45)], "ann") == [2: 105]
}

test "too many minutes on one day is refused" {
    try check_daily_limit([entry("ann", 3, 400), entry("ann", 3, 400)]) recover {
        over_daily_limit(worker, day, minutes) => worker == "ann" && day == 3 && minutes == 800
        () => false
        SheetError => false
    }
}

test "an hour at the plain rate" {
    pay_for(60, 2000, 100) == 2000 && pay_for(30, 2000, 150) == 1500
}

test "a short week has no overtime" {
    let slip = payslip([entry("ann", 1, 480), entry("ann", 2, 240)], "ann", 1200)
    slip == Payslip { worker = "ann", regular_minutes = 720, overtime_minutes = 0, weekend_minutes = 0, gross_cents = 14400 }
}

test "weekend minutes are paid at a premium" {
    let slip = payslip([entry("ann", 6, 120)], "ann", 1000)
    slip.weekend_minutes == 120 && slip.gross_cents == 2500
}

test "a worker without a rate stops the payroll" {
    try payroll([entry("ann", 1, 60), entry("bob", 1, 60)], ["ann": 1000]) recover {
        slips: List<Payslip> => false
        no_rate(worker) => worker == "bob"
        PayError => false
    }
}

test "a worker's own rate comes before the default" {
    choose_rate(Option.some("2500"), Option.some("2000")) == Option.some(2500) && choose_rate(Option.none, Option.none) == Option.none
}

test "the report ends with the total" {
    let slip = Payslip { worker = "ann", regular_minutes = 65, overtime_minutes = 0, weekend_minutes = 0, gross_cents = 1305 }
    report([slip]) == ["ann regular 1:05 overtime 0:00 weekend 0:00 pay 13.05", "total 13.05 for 1 workers"]
}

test "money and hours are formatted" {
    format_money(7) == "0.07" && format_hours(2461) == "41:01"
}

test "a long day has daily overtime" {
    let slip = payslip([entry("ann", 1, 700), entry("ann", 2, 600)], "ann", 1000)
    daily_overtime_threshold() == 600 && slip == Payslip { worker = "ann", regular_minutes = 1200, overtime_minutes = 100, weekend_minutes = 0, gross_cents = 22500 }
}

test "daily and weekly overtime add up" {
    let slip = payslip([entry("ann", 1, 650), entry("ann", 2, 650), entry("ann", 3, 650), entry("ann", 4, 650), entry("ann", 5, 650)], "ann", 1000)
    slip.regular_minutes == 2400 && slip.overtime_minutes == 850 && slip.weekend_minutes == 0
}

test "entries on one day are added up before daily overtime" {
    let slip = payslip([entry("ann", 2, 400), entry("ann", 6, 700), entry("ann", 2, 300)], "ann", 1000)
    slip.regular_minutes == 600 && slip.overtime_minutes == 100 && slip.weekend_minutes == 700
}
