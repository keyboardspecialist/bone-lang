module programs.enum_nested_data

record Leaf {
    weight: Int64,
}

enum Tree {
    leaf(value: Leaf),
    pair(left: Leaf, right: Leaf),
    tagged(label: Text, inner: (Int64, Leaf)),
}

function weight(tree: Tree) -> Int64 effects { pure } {
    return match tree {
        leaf(Leaf { weight = weight }) => weight
        pair(left, right) => left.weight + right.weight
        tagged(_, (bonus, Leaf { weight = weight })) => bonus * weight
    }
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let first = Tree.leaf(Leaf { weight = a })
    let second = Tree.pair(Leaf { weight = a }, Leaf { weight = b })
    let third = Tree.tagged("x", (a, Leaf { weight = b }))
    return weight(first) * 10000 + weight(second) * 100 + weight(third)
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, a: Int64, b: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(a, b)) + "\n")
    return 0
}
