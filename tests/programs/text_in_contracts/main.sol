module programs.text_in_contracts

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Arguments {
    function count() -> Int64 effects { process.arguments.count<Self> }
    function get(index: Int64) -> Option<Text> effects { process.arguments.get<Self> }
}

// Three to eight characters, starting at or after "a" and before "{" (lowercase).
type Username = refined Text where length(self) >= 3 && length(self) <= 8 && self >= "a" && self < "{"

function greet(name: Username) -> Text effects { pure }
requires { name.value != "root" }
ensures {
    length(result) == length(name.value) + 7
    result > "Hello"
    result == "Hello, " + name.value
}
{
    return "Hello, " + name.value
}

// Claims to add one character but adds two when the text is short.
function pad(text: Text) -> Text effects { pure }
ensures { length(result) == length(old(text)) + 1 }
{
    if length(text) < 4 { return text + "__" }
    return text + "_"
}

@entry
public function launch(console: capability Console, arguments: capability Arguments) -> ()
effects {
    console.write<console>
    process.arguments.count<arguments>
    process.arguments.get<arguments>
}
{
    let name = match arguments.get(0) {
        some(text) => text
        none => ""
    }
    if arguments.count() > 1 {
        console.write(pad(name) + "\n")
    } else {
        console.write(greet(Username(name)) + "\n")
    }
}
