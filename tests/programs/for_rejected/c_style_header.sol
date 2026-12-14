module programs.for_rejected.c_style_header

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    for (var i = 0, i < 3, i += 1) { }
    return a
}
