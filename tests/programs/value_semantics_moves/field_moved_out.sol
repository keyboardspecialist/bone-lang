module programs.value_semantics_moves.field_moved_out

record Step {
    label: Text,
    run: function(Int64) -> Int64 effects { pure },
}

function double(value: Int64) -> Int64 effects { pure } {
    return value * 2
}

@entry
public function launch(value: Int64) -> Int64 effects { pure } {
    let step = Step { label = "double", run = double }
    let result = step.run(value)
    if step.label == "double" { return result }
    return 0
}
