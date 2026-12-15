module programs.prelude_functions_rejected_arguments.length_of_record

record Box { items: List<Int64> }

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    return length(Box { items = [n] })
}
