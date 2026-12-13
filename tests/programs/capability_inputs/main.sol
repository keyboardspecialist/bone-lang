module programs.capability_inputs

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Arguments {
    function count() -> Int64 effects { process.arguments.count<Self> }
    function get(index: Int64) -> Option<Text> effects { process.arguments.get<Self> }
}

capability Configuration {
    function read(key: Text) -> Option<Text> effects { configuration.read<Self> }
}

function first_or(arguments: borrow capability Arguments, fallback: Text) -> Text
effects { process.arguments.get<arguments> } {
    let first = arguments.get(0)
    if first == Option.none { return fallback }
    if first == Option.some("alpha") { return "ALPHA" }
    return "other"
}

function second(arguments: borrow capability Arguments) -> Option<Text>
effects { process.arguments.get<arguments> } {
    return match arguments.get(0) {
        some(_) => arguments.get(1)
        none => Option.none
    }
}

@entry
public function launch(
    console: capability Console,
    arguments: capability Arguments,
    configuration: capability Configuration,
) -> Int64
effects {
    configuration.read<configuration>
    console.write<console>
    process.arguments.count<arguments>
    process.arguments.get<arguments>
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
    if arguments.get(arguments.count()) != Option.none || arguments.get(0 - 1) != Option.none {
        return 99
    }
    return arguments.count()
}
