module programs.capability_inputs

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Configuration {
    function read(key: Text) -> Option<Text> effects { configuration.read<Self> }
}

function first_or(arguments: borrow List<Text>, fallback: Text) -> Text
effects { pure } {
    let first = get(arguments, 0)
    if first == Option.none { return fallback }
    if first == Option.some("alpha") { return "ALPHA" }
    return "other"
}

function second(arguments: borrow List<Text>) -> Option<Text>
effects { pure } {
    return match get(arguments, 0) {
        some(_) => get(arguments, 1)
        none => Option.none
    }
}

@entry
public function launch(
    console: capability Console,
    arguments: List<Text>,
    configuration: capability Configuration,
) -> Int64
effects {
    configuration.read<configuration>
    console.write<console>
}
{
    console.write(first_or(arguments, "none"))
    console.write("\n")
    if second(arguments) == Option.some("beta") {
        console.write("second is beta\n")
    }
    if configuration.read("mode") == Option.some("loud") {
        console.write("LOUD\n")
    } else if configuration.read("mode") == Option.none {
        console.write("no mode\n")
    }
    if configuration.read("empty") == Option.some("") {
        console.write("empty value\n")
    }
    if get(arguments, length(arguments)) != Option.none || get(arguments, 0 - 1) != Option.none {
        return 99
    }
    return length(arguments)
}
