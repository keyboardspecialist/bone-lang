module programs.legacy_match_compound_add_call

enum Choice {
    item(value: Int64),
}

private function quotient(n: Int64) -> Int64 effects { pure } {
    return 4 / n
}

@entry
public function launch(input: Int64) -> Int64 effects { pure } {
    return match Choice.item(input) {
        item(n) => calculate(n),
    }
}

private function calculate(n: Int64) -> Int64 effects { pure } {
    var total = 9223372036854775806
    total += quotient(n)
    return total
}
