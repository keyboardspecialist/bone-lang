module programs.value_semantics_moves.function_called_twice

function double(value: Int64) -> Int64 effects { pure } {
    return value * 2
}

// A function value is data: the parameter is called twice and copied.
function apply_twice(f: function(Int64) -> Int64 effects { pure }, value: Int64) -> Int64
effects { pure }
{
    let g = f
    return f(g(f(value)))
}

/// The value main prints.
public function launch(value: Int64) -> Int64 effects { pure } {
    let h = double
    return apply_twice(h, value) + h(0)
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
