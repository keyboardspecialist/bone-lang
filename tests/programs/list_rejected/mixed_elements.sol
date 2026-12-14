module programs.list_rejected.mixed_elements

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    let xs = [a, "two"]
    return a
}
