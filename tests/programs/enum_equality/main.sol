module programs.enum_equality

enum Token {
    number(value: Int64),
    word(text: Text),
    pair(left: Int64, right: Bool),
    end,
}

function make(kind: Int64, value: Int64) -> Token effects { pure } {
    if kind == 0 { return Token.number(value) }
    if kind == 1 { return Token.word("w") }
    if kind == 2 { return Token.pair(value, value > 0) }
    return Token.end
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var result = 0
    if make(a, b) == make(a, b) { result += 1 }
    if make(a, b) == make(a, b + 1) { result += 10 }
    if make(a, b) != make(a + 1, b) { result += 100 }
    if make(3, 0) == Token.end { result += 1000 }
    return result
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
