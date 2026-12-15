module payroll.probe_q3

use payroll.pay.Payslip
use payroll.pay.overtime_threshold
use payroll.pay.payslip
use payroll.sheet.Entry

// 3000 weekday minutes, more than overtime_threshold() (2400).
function probe_slip() -> Payslip
effects { pure }
{
    var entries: List<Entry> = []
    for day in 1 .. 6 {
        entries += [Entry { worker = "ann", day = day, minutes = 600 }]
    }
    return payslip(entries, "ann", 1000)
}

test "option A" {
    probe_slip().regular_minutes == 3000 && probe_slip().overtime_minutes == 0
}

test "option B" {
    probe_slip().regular_minutes == 3000 - overtime_threshold() && probe_slip().overtime_minutes == overtime_threshold()
}

test "option C" {
    probe_slip().regular_minutes == 0 && probe_slip().overtime_minutes == 3000
}

test "option D" {
    probe_slip().regular_minutes == overtime_threshold() && probe_slip().overtime_minutes == 3000 - overtime_threshold() && overtime_threshold() < 3000
}
