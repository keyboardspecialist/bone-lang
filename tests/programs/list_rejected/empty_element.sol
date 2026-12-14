module programs.list_rejected.empty_element

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    let xs = [a, , 2]
    return a
}
