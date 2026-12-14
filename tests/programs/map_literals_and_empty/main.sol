module programs.map_literals_and_empty

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

record Shelf { name: Text, stock: Map<Text, Int64> }

enum Holder {
    nothing,
    held(entries: Map<Int64, Text>),
}

function show(m: Map<Text, Int64>) -> Text effects { pure } {
    var out = "["
    for (key, value) in m {
        if length(out) > 1 { out += ", " }
        out += key + ": " + to_text(value)
    }
    return out + "]"
}

function empty_stock() -> Map<Text, Int64> effects { pure } {
    return [:]
}

function size(m: Map<Text, Int64>) -> Int64 effects { pure } {
    return length(m)
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    // A literal takes its key and value types from its first entry.
    let prices = ["apple": 3, "pear": 5]
    let names = [1: "one", 2: "two", 3: "three"]
    let flags = [true: "yes", false: "no"]
    console.write(show(prices) + " " + names[2] + " " + flags[false] + "\n")
    // The empty map takes its types from where it is used.
    let declared: Map<Text, Int64> = [:]
    var assigned = ["x": 1]
    assigned = [:]
    let argument = size([:])
    let returned = empty_stock()
    let field = Shelf { name = "s", stock = [:] }
    let payload = Holder.held([:])
    let elements: List<Map<Text, Int64>> = [[:], ["q": 1]]
    let later_element = [["q": 1], [:]]
    let tuple: (Map<Text, Int64>, Int64) = ([:], 3)
    let option: Option<Map<Text, Int64>> = Option.some([:])
    console.write(show(declared) + show(assigned) + to_text(argument) + show(returned) + show(field.stock) + "\n")
    console.write(to_text(length(elements[0])) + to_text(length(later_element[1])) + to_text(length(tuple.0)) + "\n")
    match payload {
        held(entries) => console.write("held " + to_text(length(entries)) + "\n")
        nothing => console.write("nothing\n")
    }
    match option {
        some(m) => console.write("some " + to_text(length(m)) + "\n")
        none => console.write("none\n")
    }
    // The other operand of == and != is a context too.
    if assigned == [:] && [:] == assigned && prices != [:] {
        console.write("comparisons with [:] work\n")
    }
    // Multi-line literal with a trailing comma.
    let long = [
        "first": 1,
        "second": 2,
        "third": 3,
    ]
    console.write(show(long) + "\n")
}
