module programs.index_rejected.assign_into_call_result

function make(a: Int64) -> List<Int64> effects { pure } { return [a] }

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    make(a)[0] = 5
    return a
}
