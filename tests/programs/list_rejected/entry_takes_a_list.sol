module programs.list_rejected.entry_takes_a_list

@entry
public function launch(xs: List<Int64>) -> Int64 effects { pure } {
    return length(xs)
}
