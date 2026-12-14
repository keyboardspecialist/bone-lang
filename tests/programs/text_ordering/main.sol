module programs.text_ordering

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Arguments {
    function count() -> Int64 effects { process.arguments.count<Self> }
    function get(index: Int64) -> Option<Text> effects { process.arguments.get<Self> }
}

function mark(holds: Bool, name: Text) -> Text effects { pure } {
    if holds { return " " + name }
    return ""
}

// Every relation that holds between left and right.
function relations(left: Text, right: Text) -> Text effects { pure }
ensures {
    // Exactly one of <, == and > holds.
    left < right == !(left >= right)
    left > right == !(left <= right)
    left == right == (left <= right && left >= right)
}
{
    let less = left < right
    let at_most = left <= right
    let at_least = left >= right
    let greater = left > right
    return mark(less, "<") + mark(at_most, "<=") + mark(left == right, "==")
        + mark(left != right, "!=") + mark(at_least, ">=") + mark(greater, ">")
}

@entry
public function launch(console: capability Console, arguments: capability Arguments) -> ()
effects {
    console.write<console>
    process.arguments.count<arguments>
    process.arguments.get<arguments>
}
{
    let left = match arguments.get(0) {
        some(text) => text
        none => ""
    }
    let right = match arguments.get(1) {
        some(text) => text
        none => ""
    }
    console.write("\"" + left + "\" vs \"" + right + "\":" + relations(left, right) + "\n")
}
