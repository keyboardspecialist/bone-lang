module programs.refined_over_record

record Pair {
    left: Int64,
    right: Int64,
}

type OrderedPair = refined Pair where self.left <= self.right

function checked(left: Int64, right: Int64) -> OrderedPair effects { pure } {
    return OrderedPair(Pair { left = left, right = right })
}

@entry
public function launch(left: Int64, right: Int64) -> Int64 effects { pure } {
    let value = checked(left, right)
    if value == value { return 42 } else { return 0 }
}
