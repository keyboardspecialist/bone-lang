module programs.index_rejected.index_option

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    let maybe = Option.some([a])
    return maybe[0]
}
