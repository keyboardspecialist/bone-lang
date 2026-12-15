module programs.quantifier_rejected.source_is_a_function

function items() -> List<Int64> effects { pure } {
    return [1]
}

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    return count x in items { true }
}
