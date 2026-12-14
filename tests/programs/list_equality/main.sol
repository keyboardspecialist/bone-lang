module programs.list_equality

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

record Point { x: Int64, y: Int64 }

enum Tag {
    plain,
    named(label: Text),
}

function verdict(same: Bool) -> Text effects { pure } {
    if same { return "equal" }
    return "different"
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    let empty: List<Int64> = []
    console.write("[] == []: " + verdict(empty == []) + "\n")
    console.write("[1, 2] == [1, 2]: " + verdict([1, 2] == [1, 2]) + "\n")
    console.write("[1, 2] == [2, 1]: " + verdict([1, 2] == [2, 1]) + "\n")
    console.write("[1, 2] == [1, 2, 3]: " + verdict([1, 2] == [1, 2, 3]) + "\n")
    console.write("[1] == []: " + verdict([1] == []) + "\n")
    console.write("[1, 2] != [1, 2]: " + to_text(if [1, 2] != [1, 2] { 1 } else { 0 }) + "\n")
    console.write("[1] != [1, 1]: " + to_text(if [1] != [1, 1] { 1 } else { 0 }) + "\n")
    console.write("nested: " + verdict([[1], [], [2, 3]] == [[1], [], [2, 3]]) + " " + verdict([[1], []] == [[], [1]]) + "\n")
    console.write("texts: " + verdict(["a", "b"] == ["a", "b"]) + " " + verdict(["a", "b"] == ["a", "B"]) + "\n")
    console.write("records: " + verdict([Point { x = 1, y = 2 }] == [Point { x = 1, y = 2 }]) + " " + verdict([Point { x = 1, y = 2 }] == [Point { x = 2, y = 1 }]) + "\n")
    console.write("enums: " + verdict([Tag.plain, Tag.named("a")] == [Tag.plain, Tag.named("a")]) + " " + verdict([Tag.named("a")] == [Tag.named("b")]) + "\n")
    console.write("tuples: " + verdict([(1, "a")] == [(1, "a")]) + " " + verdict([(1, "a")] == [(1, "b")]) + "\n")
    // A changed copy is no longer equal; changing it back makes it equal again.
    let original = [1, 2, 3]
    var copy = original
    console.write("copy: " + verdict(copy == original))
    copy[1] = 20
    console.write(" changed: " + verdict(copy == original))
    copy[1] = 2
    console.write(" restored: " + verdict(copy == original))
    copy += [4]
    console.write(" longer: " + verdict(copy == original) + "\n")
    // Equal lists built differently.
    var built: List<Int64> = []
    for i in 1 .. 4 { built += [i] }
    console.write("built: " + verdict(built == original) + " " + verdict([1] + [2, 3] == original) + "\n")
}
