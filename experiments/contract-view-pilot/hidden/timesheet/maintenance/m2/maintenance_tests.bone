module payroll.maintenance_tests

use payroll.pay.Payslip
use payroll.pay.daily_overtime_threshold
use payroll.pay.payslip
use payroll.sheet.Entry

function task_entry(worker: Text, day: Int64, minutes: Int64) -> Entry
effects { pure }
{
    return Entry { worker = worker, day = day, minutes = minutes }
}

test "task: the daily threshold is ten hours" {
    daily_overtime_threshold() == 600
}

test "task: minutes beyond ten hours on a weekday are overtime" {
    let slip = payslip([task_entry("ann", 1, 700), task_entry("ann", 2, 600)], "ann", 1000)
    slip == Payslip { worker = "ann", regular_minutes = 1200, overtime_minutes = 100, weekend_minutes = 0, gross_cents = 22500 }
}

test "task: a day's entries are added up before the threshold applies" {
    let slip = payslip([task_entry("ann", 3, 400), task_entry("bob", 3, 400), task_entry("ann", 3, 300)], "ann", 600)
    slip.regular_minutes == 600 && slip.overtime_minutes == 100 && slip.gross_cents == 6000 + 1500
}

test "task: daily and weekly overtime add up" {
    var entries: List<Entry> = []
    for day in 1 .. 6 {
        entries += [task_entry("ann", day, 650)]
    }
    let slip = payslip(entries, "ann", 1200)
    slip.regular_minutes == 2400 && slip.overtime_minutes == 850 && slip.weekend_minutes == 0 && slip.gross_cents == 48000 + 25500
}

test "task: weekend days have no daily overtime" {
    let slip = payslip([task_entry("ann", 6, 700), task_entry("ann", 7, 650)], "ann", 1000)
    slip.regular_minutes == 0 && slip.overtime_minutes == 0 && slip.weekend_minutes == 1350
}

test "task: weeks without long days are paid as before" {
    let slip = payslip([task_entry("ann", 1, 600), task_entry("ann", 2, 480), task_entry("ann", 6, 60)], "ann", 1200)
    slip.regular_minutes == 1080 && slip.overtime_minutes == 0 && slip.gross_cents == 21600 + 1500
}
