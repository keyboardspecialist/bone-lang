module programs.index_rejected.index_int

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return a[0]
}
