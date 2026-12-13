module programs.legacy_record_divide_inputs

record Pair { left: Int64, right: Int64 }

function divide(a: Int64, b: Int64) -> Int64 effects { pure } {
    let pair = Pair { left = a, right = b }
    return pair.left / pair.right
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return divide(a, b)
}
