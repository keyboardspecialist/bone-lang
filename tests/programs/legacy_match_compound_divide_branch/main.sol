module programs.legacy_match_compound_divide_branch

enum Choice {
    item(value: Int64),
}

private function quotient(n: Int64) -> Int64 effects { pure } {
    return 4 / n
}

private function shrink(value: Int64) -> Int64 effects { pure } {
    return value - 1
}

@entry
public function launch(input: Int64) -> Int64 effects { pure } {
    return match Choice.item(input) {
        item(n) => calculate(n),
    }
}

private function calculate(n: Int64) -> Int64 effects { pure } {
    var total = 84
    total /= if n < 0 {
        2
    } else {
        total = 100
        shrink(quotient(n))
    }
    return total
}
