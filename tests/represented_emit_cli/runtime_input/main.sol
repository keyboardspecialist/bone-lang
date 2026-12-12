module conformance.p44_guard_call_runtime_input

enum Choice {
    item(value: Int64),
}

private function guard(n: Int64) -> Bool effects { pure } {
    return (8 / n) > 2
}

@entry
public function launch(input: Int64) -> Int64 effects { pure } {
    return match Choice.item(input) {
        item(n) if guard(n) => 42,
        item(_) => 7,
    }
}
