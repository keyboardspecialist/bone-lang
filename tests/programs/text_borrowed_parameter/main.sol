module programs.text_borrowed_parameter

function length_class(word: borrow Text) -> Int64 effects { pure } {
    if word == "short" { return 1 }
    return 2
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let word = if a > 0 { "short" } else { "something longer" }
    let first = length_class(word)
    let second = length_class(word)
    return first * 10 + second + b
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
