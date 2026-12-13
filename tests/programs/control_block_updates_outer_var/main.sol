module programs.control_block_updates_outer_var

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var total = 0
    {
        let temporary = a * b
        total = temporary + 1
    }
    return total
}
