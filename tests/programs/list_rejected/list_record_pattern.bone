module programs.list_rejected.list_record_pattern

enum Holder {
    holds(items: List<Int64>),
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    let holder = Holder.holds([a])
    return match holder {
        holds(List { }) => 1
    }
}
