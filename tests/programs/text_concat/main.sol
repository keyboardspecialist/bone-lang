module programs.text_concat

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

function bracket(text: Text) -> Text effects { pure } {
    return "[" + text + "]"
}

function argument(arguments: borrow List<Text>, index: Int64) -> Text
effects { pure }
{
    return match get(arguments, index) {
        some(text) => text
        none => ""
    }
}

@entry
public function launch(console: capability Console, arguments: List<Text>) -> ()
effects {
    console.write<console>
}
{
    let first = argument(arguments, 0)
    let second = argument(arguments, 1)
    let joined = first + second
    // The empty text is the identity on both sides.
    if joined + "" == joined && "" + joined == joined { console.write("identity\n") }
    // Joining is associative but not commutative.
    if (first + second) + "!" == first + (second + "!") { console.write("associative\n") }
    if first + second == second + first { console.write("commutes here\n") }
    // Lengths add up.
    if length(joined) == length(first) + length(second) { console.write("lengths add\n") }
    console.write(bracket(first) + bracket(second) + bracket(joined) + "\n")
    console.write(bracket(bracket(bracket(joined + joined))) + "\n")
    console.write(to_text(length(arguments)) + " arguments, " + to_text(length(joined)) + " characters\n")
}
