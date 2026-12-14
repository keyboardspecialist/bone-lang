module programs.option_match

record Reading {
    label: Text,
    value: Option<Int64>,
}

function classify(reading: Reading) -> Int64 effects { pure } {
    return match reading {
        Reading { value = some(amount) } if amount > 100 => 3
        Reading { value = some(_) } => 2
        Reading { value = none() } => 1
    }
}

function flatten(nested: Option<Option<Int64>>) -> Int64 effects { pure } {
    return match nested {
        some(some(inner)) => inner
        some(none()) => 0 - 1
        none => 0 - 2
    }
}

function first_present(left: Option<Int64>, right: Option<Int64>) -> Option<Int64>
effects { pure } {
    return match (left, right) {
        (some(value), _) => Option.some(value),
        (none(), some(value)) => Option.some(value),
        (none(), none()) => Option.none
    }
}

function or_default(value: Option<Int64>, fallback: Int64) -> Int64 effects { pure } {
    return match value {
        some(inner) => inner
        _ => fallback
    }
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let present = Reading { label = "present", value = Option.some(a) }
    let absent = Reading { label = "absent", value = Option.none }
    let left = if a > 0 { Option.some(a) } else { Option.none }
    let right = if b > 0 { Option.some(b) } else { Option.none }
    return classify(present) * 100000 + classify(absent) * 10000
        + or_default(first_present(left, right), 9) * 100
        + flatten(Option.some(left)) + flatten(Option.none) + 3
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, a: Int64, b: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(a, b)) + "\n")
    return 0
}
