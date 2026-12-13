module programs.legacy_arguments_out_of_range

capability Arguments {
    function count() -> Int64 effects { process.arguments.count<Self> }
    function get(index: Int64) -> Option<Text> effects { process.arguments.get<Self> }
}

@entry
public function launch(arguments: capability Arguments) -> Int64
effects { process.arguments.count<arguments> process.arguments.get<arguments> } {
    if arguments.get(-1) == Option.none
        && arguments.get(99) == Option.none
        && arguments.get(0) == Option.some("first") {
        return arguments.count()
    } else {
        return 100
    }
}
