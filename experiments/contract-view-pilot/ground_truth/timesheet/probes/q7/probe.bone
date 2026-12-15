module payroll.probe_q7

use payroll.pay.payslip
use payroll.sheet.Entry

function probe_gross() -> Int64
effects { pure }
{
    let entries = [Entry { worker = "ann", day = 2, minutes = 2 }, Entry { worker = "ann", day = 7, minutes = 2 }]
    return payslip(entries, "ann", 100).gross_cents
}

test "option A" {
    probe_gross() == 7
}

test "option B" {
    probe_gross() == 8
}

test "option C" {
    probe_gross() == 6
}

test "option D" {
    probe_gross() == 4
}
