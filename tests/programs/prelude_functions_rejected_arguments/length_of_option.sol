module programs.prelude_functions_rejected_arguments.length_of_option

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    return length(Option.some(n))
}
