module conformance.p44_guard_call

enum Choice {
    item(value: Int64),
}

private function guard(n: Int64) -> Bool effects { pure } {
    return (8 / n) > 2
}

@entry
public function launch() -> Int64 effects { pure } {
    return match Choice.item(0) {
        item(n) if guard(n) => 42,
        item(_) => 7,
    }
}
