module programs.record_equality

record Tag {
    name: Text,
    weight: Int64,
}

record Item {
    tag: Tag,
    present: Bool,
}

@entry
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
