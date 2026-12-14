module programs.text_to_int

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Arguments {
    function count() -> Int64 effects { process.arguments.count<Self> }
    function get(index: Int64) -> Option<Text> effects { process.arguments.get<Self> }
}

function describe(text: Text) -> Text effects { pure } {
    return match to_int(text) {
        some(value) => "some(" + to_text(value) + ")"
        none => "none"
    }
}

// Each argument and what to_int makes of it, one per line.
@entry
public function launch(console: capability Console, arguments: capability Arguments) -> Int64
effects {
    console.write<console>
    process.arguments.count<arguments>
    process.arguments.get<arguments>
}
{
    var parsed = 0
    var index = 0
    let count = arguments.count()
    while index < count decreases { count - index } {
        match arguments.get(index) {
            some(text) => {
                console.write("\"" + text + "\" -> " + describe(text) + "\n")
                if describe(text) != "none" { parsed += 1 }
            }
            none => { }
        }
        index += 1
    }
    return parsed
}
