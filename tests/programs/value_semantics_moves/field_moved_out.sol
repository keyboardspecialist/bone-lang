module programs.value_semantics_moves.field_moved_out

record Step {
    label: Text,
    run: function(Int64) -> Int64 effects { pure },
}

function double(value: Int64) -> Int64 effects { pure } {
    return value * 2
}

function negate(value: Int64) -> Int64 effects { pure } {
    return 0 - value
}

// Reading a function field copies it: the record stays usable afterwards.
/// The value main prints.
public function launch(value: Int64) -> Int64 effects { pure } {
    var step = Step { label = "double", run = double }
    let taken = step.run
    let result = step.run(value) + taken(value)
    step.run = negate
    if step.label == "double" { return result * 1000 + step.run(value) + taken(1) }
    return 0
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, value: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(value)) + "\n")
    return 0
}
