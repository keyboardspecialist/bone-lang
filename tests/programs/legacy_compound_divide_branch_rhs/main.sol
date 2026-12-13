module programs.legacy_compound_divide_branch_rhs

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    var total = 84
    total /= if n < 0 {
        2
    } else {
        total = 100
        4 / n - (total - 99)
    }
    return total
}
