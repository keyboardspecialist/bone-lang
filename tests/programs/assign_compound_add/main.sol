module programs.assign_compound_add

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var total = a
    total += b
    return total
}
