module programs.list_rejected.element_then_entry

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    let xs = [a, 2: 3]
    return a
}
