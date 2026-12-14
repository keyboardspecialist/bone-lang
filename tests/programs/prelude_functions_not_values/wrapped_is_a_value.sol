module programs.prelude_functions_not_values.wrapped_is_a_value

record Holder {
    count: function(Text) -> Int64 effects { pure },
}

function apply(f: function(Text) -> Int64 effects { pure }, text: Text) -> Int64 effects { pure } {
    return f(text)
}

/// The value main prints.
public function launch(value: Int64) -> Int64 effects { pure } {
    let f = apply_length
    return apply(f, "abc") + apply(apply_length, "héllo") * 10
}

// A function of the program that calls the prelude function is a value.
function apply_length(text: Text) -> Int64 effects { pure } {
    return length(text)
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
