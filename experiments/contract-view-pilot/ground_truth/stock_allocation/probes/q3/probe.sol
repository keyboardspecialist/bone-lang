module allocation.probe_q3

use allocation.stock.on_hand
use allocation.stock.take

test "option A" {
    var stock = ["bolt": 2, "nut": 7]
    let taken = take(stock, "bolt", 5)
    taken == 2 && on_hand(stock, "bolt") == 0 && on_hand(stock, "nut") == 7
}

test "option B" {
    var stock = ["bolt": 2, "nut": 7]
    let taken = take(stock, "bolt", 5)
    taken == 5 && on_hand(stock, "bolt") == -3 && on_hand(stock, "nut") == 7
}

test "option C" {
    var stock = ["bolt": 2, "nut": 7]
    let taken = take(stock, "bolt", 5)
    taken == 0 && stock == ["bolt": 2, "nut": 7]
}

// Holds only if the call stops with a precondition violation.
test "option D" {
    var stock = ["bolt": 2, "nut": 7]
    take(stock, "bolt", 5)
    false
}
