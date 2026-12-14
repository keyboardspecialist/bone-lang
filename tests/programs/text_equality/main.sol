module programs.text_equality

function code(word: Text) -> Int64 effects { pure } {
    if word == "alpha" {
        return 1
    } else if word == "alphabet" {
        return 2
    } else if word == "" {
        return 3
    } else if word != "beta" {
        return 4
    }
    return 5
}

function pick(selector: Int64) -> Text effects { pure } {
    if selector == 1 { return "alpha" }
    if selector == 2 { return "alphabet" }
    if selector == 3 { return "" }
    if selector == 4 { return "alphA" }
    return "beta"
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return code(pick(a)) * 10 + code(pick(b))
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
