module conformance.p44_guard_call.ordinary

enum Choice {
    item(value: Int64),
}

private function guard(n: Int64) -> Bool effects { pure } {
    return (8 / n) > 2
}

private function identity(n: Int64) -> Int64 effects { pure } {
    return n
}

@entry
public function launch() -> Int64 effects { pure } {
    let value = identity(2)
    return match Choice.item(value) {
        item(n) if guard(n) => 42,
        item(_) => 7,
    }
}
