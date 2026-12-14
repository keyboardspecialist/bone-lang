module programs.for_rejected.variable_after_the_loop

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    for i in 0 .. 3 { }
    return i
}
