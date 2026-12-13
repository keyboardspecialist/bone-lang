module programs.order_compound_reads_target_first

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var total = a
    total += {
        total = 100
        b
    }
    return total
}
