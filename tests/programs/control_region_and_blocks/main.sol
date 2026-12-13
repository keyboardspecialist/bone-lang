module programs.control_region_and_blocks

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var total = a
    region scratch {
        let temporary = total * b
        total = temporary + 1
    }
    return total
}
