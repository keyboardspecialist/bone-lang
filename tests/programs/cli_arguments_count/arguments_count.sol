module run.arguments_count

@entry
public function launch(arguments: List<Text>) -> Int64 effects { pure } {
    return length(arguments)
}
