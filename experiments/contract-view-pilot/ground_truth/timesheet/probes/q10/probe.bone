module payroll.probe_q10

use payroll.pay.PayError
use payroll.pay.Payslip
use payroll.pay.payroll
use payroll.sheet.Entry

function probe_outcome() -> Text
effects { pure }
{
    let entries = [Entry { worker = "ann", day = 1, minutes = 60 }, Entry { worker = "bob", day = 1, minutes = 60 }]
    return try payroll(entries, ["bob": 0]) recover {
        slips: List<Payslip> => "slips " + to_text(length(slips))
        no_rate(worker) => "no_rate " + worker
        bad_rate(worker, cents) => "bad_rate " + worker + " " + to_text(cents)
    }
}

test "option A" {
    probe_outcome() == "bad_rate bob 0"
}

test "option B" {
    probe_outcome() == "slips 1"
}

test "option C" {
    probe_outcome() == "no_rate ann"
}

// Holds only if the call stops with a precondition violation.
test "option D" {
    probe_outcome()
    false
}
