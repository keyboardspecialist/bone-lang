module allocation.probe_q7

use allocation.plan.Fill
use allocation.plan.LineResult
use allocation.plan.OrderResult
use allocation.plan.fill_rate

function probe_results() -> List<OrderResult>
effects { pure }
{
    return [
        OrderResult { id = "a", fill = Fill.partial, lines = [LineResult { sku = "w", requested = 2, allocated = 1 }] },
        OrderResult { id = "b", fill = Fill.complete, lines = [LineResult { sku = "g", requested = 1, allocated = 1 }] },
    ]
}

test "option A" {
    fill_rate(probe_results()) == 66
}

test "option B" {
    fill_rate(probe_results()) == 67
}

test "option C" {
    fill_rate(probe_results()) == 0
}

test "option D" {
    fill_rate(probe_results()) == 100
}
