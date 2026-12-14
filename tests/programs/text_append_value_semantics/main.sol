module programs.text_append_value_semantics

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

function keep(text: Text) -> Text
effects { pure }
{
    return text
}

function grow(out: inout Text, piece: Text) -> ()
effects { pure }
{
    for index in 0 .. 3 {
        out += piece
    }
}

function build(count: Int64) -> Text
effects { pure }
{
    var out = ""
    for index in 0 .. count {
        out += "abcdefghij"
        if length(out) > 0 && out != "zzz" && out > "a" {
            out += ""
        }
    }
    return out
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    var out = "a"
    out += "b"
    let first = out
    out += "c"
    let second = out
    out += "d"
    out += "e"
    let third = keep(out)
    out += "f"
    console.write(first + " " + second + " " + third + " " + out + "\n")

    // The right-hand side reads and changes the target.
    var twice = "x"
    twice += "y"
    twice += twice
    twice += twice + "!"
    console.write(twice + "\n")
    var nested = "p"
    nested += "q"
    nested += {
        nested += "r"
        nested
    }
    console.write(nested + "\n")
    var seen = "m"
    seen += "n"
    let before = seen + ""
    seen += "o"
    console.write(before + " " + seen + "\n")

    // A list keeps what it was given.
    var lines: List<Text> = []
    var line = ""
    for index in 0 .. 4 {
        line += to_text(index)
        lines += [line]
    }
    for kept in lines {
        console.write(kept + ";")
    }
    console.write("\n")

    // A variable declared in a loop starts again each time.
    var total = ""
    for round in 0 .. 3 {
        var part = "<"
        part += to_text(round)
        part += ">"
        total += part
        part += "ignored"
    }
    console.write(total + "\n")

    var passed = "in"
    passed += "out"
    let held = passed
    grow(passed, "+")
    passed += "."
    console.write(held + " " + passed + "\n")

    let big = build(30000)
    console.write(to_text(length(big)) + "\n")

    var empty = ""
    empty += ""
    let nothing = empty
    empty += "now"
    console.write("[" + nothing + "] [" + empty + "]\n")
}
