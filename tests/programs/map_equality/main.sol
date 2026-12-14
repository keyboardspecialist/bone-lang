module programs.map_equality

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

record Bag { items: Map<Text, Int64> }

function check(console: borrow capability Console, label: Text, condition: Bool) -> ()
effects { console.write<console> }
{
    if condition { console.write(label + ": true\n") } else { console.write(label + ": false\n") }
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    let a = ["x": 1, "y": 2, "z": 3]
    let b = ["z": 3, "x": 1, "y": 2]
    check(console, "same entries, other order", a == b)
    check(console, "not different", a != b)
    check(console, "one value differs", a == ["x": 1, "y": 2, "z": 4])
    check(console, "one key differs", a == ["x": 1, "y": 2, "w": 3])
    check(console, "one entry more", a == ["x": 1, "y": 2, "z": 3, "w": 0])
    check(console, "one entry fewer", a == ["x": 1, "y": 2])
    check(console, "differs by one value with !=", a != ["x": 1, "y": 20, "z": 3])
    var built: Map<Text, Int64> = [:]
    built["y"] = 2
    built["q"] = 0
    built["z"] = 3
    built["x"] = 1
    built = remove(built, "q")
    check(console, "built in another order", built == a)
    check(console, "keys lists differ in order", keys(built) == keys(a))
    check(console, "empty maps", ["k": 1] != ["k": 1] || remove(["k": 1], "k") == [:])
    check(console, "in records", Bag { items = a } == Bag { items = b })
    check(console, "in lists, order of entries ignored", [a, b] == [b, a])
    check(console, "maps of maps", ["o": a] == ["o": b])
    check(console, "maps of maps, inner differs", ["o": a, "p": b] == ["p": b, "o": remove(built, "x")])
}
