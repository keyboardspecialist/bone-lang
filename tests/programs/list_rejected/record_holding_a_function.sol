module programs.list_rejected.record_holding_a_function

record Ops { apply: function(Int64) -> Int64 effects { pure } }

function count(ops: List<Ops>) -> Int64 effects { pure } { return length(ops) }

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return a
}
