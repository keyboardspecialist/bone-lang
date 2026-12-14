module programs.list_rejected.none_first

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    let xs = [Option.none, Option.some(a)]
    return a
}
