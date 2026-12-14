module programs.text_to_int

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

function describe(text: Text) -> Text effects { pure } {
    return match to_int(text) {
        some(value) => "some(" + to_text(value) + ")"
        none => "none"
    }
}

// Each argument and what to_int makes of it, one per line.
@entry
public function launch(console: capability Console, arguments: List<Text>) -> Int64
effects {
    console.write<console>
}
{
    var parsed = 0
    var index = 0
    let count = length(arguments)
    while index < count decreases { count - index } {
        match get(arguments, index) {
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
