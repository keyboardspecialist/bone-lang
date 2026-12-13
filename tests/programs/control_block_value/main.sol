module programs.control_block_value

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let total = {
        let doubled = a * 2
        let shifted = doubled + b
        shifted * shifted
    }
    let nothing = {
        let ignored = total
    }
    if nothing == () { return total } else { return 0 }
}
