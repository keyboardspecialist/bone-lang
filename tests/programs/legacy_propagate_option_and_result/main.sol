module programs.legacy_propagate_option_and_result

function advance(value: Option<Int64>) -> Option<Int64> effects { pure } {
    let item = match value {
        some(inner) => inner
        none => { return Option.none }
    }
    return Option.some(item + 1)
}

function adapt(value: Result<Int64, Text>) -> Result<Bool, Text> effects { pure } {
    let item = value?
    return ok(item == 7)
}

function unit_success(value: Option<()>) -> Option<()> effects { pure } {
    let item = match value {
        some(inner) => inner
        none => { return Option.none }
    }
    return Option.some(item)
}

@entry
public function launch() -> Int64 effects { pure } {
    let advanced = advance(Option.some(41))
    let absent = advance(Option.none)
    let adapted = adapt(ok(7))
    let failed = adapt(err("error"))
    let unit = unit_success(Option.some(()))
    return if advanced == Option.some(42) && absent == Option.none && adapted == ok(true)
        && failed == err("error") && unit == Option.some(()) { 73 } else { 0 }
}
