module programs.list_rejected.element_against_declared_type

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    let xs: List<Text> = ["one", a]
    return a
}
