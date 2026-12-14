module programs.function_values

function increment(value: Int64) -> Int64 effects { pure } { return value + 1 }
function double(value: Int64) -> Int64 effects { pure } { return value * 2 }
function square(value: Int64) -> Int64 effects { pure }
requires { value < 1000 }
{
    return value * value
}

function apply(callback: function(Int64) -> Int64 effects { pure }, value: Int64)
-> Int64 effects { pure } {
    return callback(value)
}

function choose(selector: Int64) -> function(Int64) -> Int64 effects { pure }
effects { pure } {
    if selector == 0 { return increment }
    if selector == 1 { return double }
    return square
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let chosen = choose(a)
    let direct = chosen(b)
    let named = double
    return apply(choose(a), apply(choose(a), b)) * 1000 + direct + apply(named, 0)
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
