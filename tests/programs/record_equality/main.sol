module programs.record_equality

record Tag {
    name: Text,
    weight: Int64,
}

record Item {
    tag: Tag,
    present: Bool,
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let first = Item { tag = Tag { name = "bolt", weight = a }, present = true }
    let second = Item { tag = Tag { name = "bolt", weight = b }, present = true }
    let third = Item { tag = Tag { name = "nut", weight = a }, present = true }
    var result = 0
    if first == second { result += 1 }
    if first != third { result += 10 }
    if first.tag == second.tag { result += 100 }
    if first == first { result += 1000 }
    return result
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
