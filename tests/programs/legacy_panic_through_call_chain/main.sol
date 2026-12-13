module programs.legacy_panic_through_call_chain

function leaf(value: Int64) -> Int64 effects { panic } {
    if value == 0 { panic "leaf\n" } else { () }
    return value
}

function relay(value: Int64) -> Int64 effects { panic } {
    return leaf(value) + 3
}

@entry
public function launch(value: Int64) -> Int64 effects { panic } {
    return relay(value + 1) * 2
}
