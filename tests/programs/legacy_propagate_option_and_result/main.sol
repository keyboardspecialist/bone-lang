module programs.legacy_propagate_option_and_result

function advance(value: Option<Int64>) -> Option<Int64> effects { pure } {
    let item = match value {
        some(inner) => inner
        none => { return Option.none }
    }
    return Option.some(item + 1)
}

function parse(value: Int64) -> Int64 effects { fails<Text> } {
    if value < 0 { fail "error" }
    return value
}

function adapt(value: Int64) -> Bool effects { fails<Text> } {
    let item = try parse(value)
    return item == 7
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
    let adapted = try adapt(7) recover { Text => false }
    let other = try adapt(8) recover { Text => true }
    let failed = try adapt(0 - 1) recover { Text => true }
    let unit = unit_success(Option.some(()))
    return if advanced == Option.some(42) && absent == Option.none && adapted && !other
        && failed && unit == Option.some(()) { 73 } else { 0 }
}
