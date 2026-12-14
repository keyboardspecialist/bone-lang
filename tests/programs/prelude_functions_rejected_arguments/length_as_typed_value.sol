module programs.prelude_functions_rejected_arguments.length_as_typed_value

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    let f: function(List<Int64>) -> Int64 effects { pure } = length
    return f([n])
}
