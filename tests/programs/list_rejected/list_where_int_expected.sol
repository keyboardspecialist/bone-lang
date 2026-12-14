module programs.list_rejected.list_where_int_expected

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    let x: Int64 = [a]
    return x
}
