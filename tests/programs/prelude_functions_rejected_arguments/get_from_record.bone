module programs.prelude_functions_rejected_arguments.get_from_record

record Box { items: List<Int64> }

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    let c = get(Box { items = [n] }, 0)
    return n
}
