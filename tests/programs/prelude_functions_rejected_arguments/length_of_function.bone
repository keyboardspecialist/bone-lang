module programs.prelude_functions_rejected_arguments.length_of_function

function twice(x: Int64) -> Int64 effects { pure } {
    return x * 2
}

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    return length(twice)
}
