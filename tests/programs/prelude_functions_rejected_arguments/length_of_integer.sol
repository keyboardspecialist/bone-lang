module programs.prelude_functions_rejected_arguments.length_of_integer

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    return length(n)
}
