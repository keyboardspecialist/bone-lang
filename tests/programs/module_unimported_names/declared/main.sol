module declared.main

record Holder {
    point: Point,
}

function shade(color: Color) -> Int64 effects { pure } {
    return 1
}

@entry
public function launch() -> Int64 effects { pure } {
    return 0
}
