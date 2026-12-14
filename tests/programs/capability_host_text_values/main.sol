module programs.capability_host_text_values

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Configuration {
    function read(key: Text) -> Option<Text> effects { configuration.read<Self> }
}

function emit(console: borrow capability Console, value: Option<Text>) -> Bool
effects { console.write<console> } {
    if value == Option.none { return false }
    if value == Option.some("skip") { return true }
    console.write("<value>\n")
    return true
}

@entry
public function launch(
    console: capability Console,
    arguments: List<Text>,
    configuration: capability Configuration,
) -> ()
effects {
    configuration.read<configuration>
    console.write<console>
}
{
    var index = 0
    let count = length(arguments)
    while index < count decreases { count - index } {
        let argument = get(arguments, index)
        if argument == configuration.read("match") {
            console.write("match\n")
        } else if emit(console, argument) {
            console.write("argument\n")
        }
        index += 1
    }
}
