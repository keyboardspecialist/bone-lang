module allocation.probe_q8

use allocation.cli.InputError
use allocation.cli.Request
use allocation.cli.parse_request
use allocation.stock.OrderLine

function probe_words() -> List<Text>
effects { pure }
{
    return ["w", "5", "order", "a", "1", "any", "w", "-2"]
}

test "option A" {
    try parse_request(probe_words()) recover {
        request: Request => false
        bad_number(position, _) => position == 8
        InputError => false
    }
}

test "option B" {
    try parse_request(probe_words()) recover {
        request: Request => false
        missing_value(_) => true
        InputError => false
    }
}

test "option C" {
    try parse_request(probe_words()) recover {
        request: Request => length(request.orders) == 1 && length(request.orders[0].lines) == 0
        InputError => false
    }
}

test "option D" {
    try parse_request(probe_words()) recover {
        request: Request => request.orders[0].id == "a" && request.orders[0].lines == [OrderLine { sku = "w", quantity = -2 }]
        InputError => false
    }
}
