module billing.change_tests

use billing.money.Cents
use billing.money.allocate
use billing.money.format_cents

test "leftover cents go to the largest remainders, earlier first on a tie" {
    allocate(Cents(10), [1, 1, 1, 1, 1, 1, 1]) == [Cents(2), Cents(2), Cents(2), Cents(1), Cents(1), Cents(1), Cents(1)] && allocate(Cents(100), [3, 0, 7, 0, 5]) == [Cents(20), Cents(0), Cents(47), Cents(0), Cents(33)]
}

test "a part with a larger remainder later in the list still comes first" allocate(Cents(5), [1, 3, 2, 3]) == [Cents(0), Cents(2), Cents(1), Cents(2)] && allocate(Cents(1), [1, 2]) == [Cents(0), Cents(1)] && allocate(Cents(9), [2, 1, 4]) == [Cents(3), Cents(1), Cents(5)]

test "nothing to allocate and exact shares" allocate(Cents(0), [0, 3]) == [Cents(0), Cents(0)] && allocate(Cents(60), [1, 2, 3]) == [Cents(10), Cents(20), Cents(30)]

test "money is grouped by thousands at every size" {
    format_cents(1) == "0.01" && format_cents(99_900) == "999.00" && format_cents(100_000) == "1,000.00" && format_cents(100_000_100) == "1,000,001.00" && format_cents(1_234_005_067) == "12,340,050.67" && format_cents(100_000_000_000) == "1,000,000,000.00"
}

test "negative money keeps its sign and grouping" format_cents(-1) == "-0.01" && format_cents(-100_000) == "-1,000.00" && format_cents(-205_000_399) == "-2,050,003.99"
