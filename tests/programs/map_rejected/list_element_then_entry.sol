module programs.map_rejected.list_element_then_entry

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    let m = [1, 2: 3]
    return n
}
