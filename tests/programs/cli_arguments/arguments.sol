module run.arguments

@entry
public function launch(arguments: List<Text>) -> Int64
effects { pure } {
    if get(arguments, -1) == Option.none
        && get(arguments, 99) == Option.none
        && get(arguments, 0) == Option.some("first") {
        return length(arguments)
    } else {
        return 100
    }
}
