module payroll.probe_q6

use payroll.pay.pay_for

test "option A" {
    pay_for(1, 1000, 100) == 16
}

test "option B" {
    pay_for(1, 1000, 100) == 17
}

test "option C" {
    pay_for(1, 1000, 100) == 0
}

test "option D" {
    pay_for(1, 1000, 100) == 1000
}
