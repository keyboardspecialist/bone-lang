module programs.list_value_semantics_locals

// A list is a value: every other holder keeps the value it was given, however
// the list it came from changes afterwards.

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

record Holder { items: List<Int64>, tag: Text }
record Pair { a: List<Int64>, b: List<Int64> }

enum Box {
    empty,
    full(items: List<Int64>),
}

function show(xs: List<Int64>) -> Text effects { pure } {
    var out = "["
    for i in 0 .. length(xs) {
        if i > 0 { out += "," }
        out += to_text(xs[i])
    }
    return out + "]"
}

function unbox(box: Box) -> Text effects { pure } {
    return match box {
        full(items) => show(items)
        empty => "empty"
    }
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    // Copies in a let, a record, an enum payload, an Option, a tuple, a block and an if.
    var a = [1, 2, 3]
    let copy = a
    let holder = Holder { items = a, tag = "h" }
    let box = Box.full(a)
    let maybe = Option.some(a)
    let pair = (a, a)
    let block = { a }
    let chosen = if length(a) > 1 { a } else { [0] }
    a[0] = 100
    a += [4]
    console.write("a " + show(a) + "\n")
    console.write("copy " + show(copy) + " holder " + show(holder.items) + " box " + unbox(box) + "\n")
    match maybe {
        some(value) => console.write("option " + show(value))
        none => console.write("none")
    }
    console.write(" tuple " + show(pair.0) + show(pair.1) + " block " + show(block) + " if " + show(chosen) + "\n")
    // Changing the copy leaves the original alone.
    var b = a
    b[1] = -2
    b += [5]
    console.write("a " + show(a) + " b " + show(b) + "\n")
    // Two variables assigned from each other, then both changed.
    var s = [1, 2, 3]
    var t = s
    s = t
    t[0] = 10
    s[1] = 20
    console.write("s " + show(s) + " t " + show(t) + "\n")
    // Two fields from the same list.
    var xs = [7, 8]
    var both = Pair { a = xs, b = xs }
    both.a[0] = 70
    xs[1] = 80
    console.write("pair " + show(both.a) + show(both.b) + " xs " + show(xs) + "\n")
    // A field assigned from the other field, then each changed.
    var rec = Pair { a = [1], b = [2] }
    let saved = rec
    rec.a = rec.b
    rec.a[0] = 22
    rec.b += rec.a
    console.write("rec " + show(rec.a) + show(rec.b) + " saved " + show(saved.a) + show(saved.b) + "\n")
    // A match binding keeps its value when the matched variable changes.
    var current = Box.full([1, 2])
    match current {
        full(items) => {
            current = Box.full([9])
            console.write("bound " + show(items) + " now " + unbox(current) + "\n")
        }
        empty => console.write("empty\n")
    }
    // A record copied, then the copy's list changed through a nested place.
    var original = Holder { items = [1, 2], tag = "x" }
    let items = original.items
    var other = original
    original.items[0] = 50
    other.items += [3]
    console.write("original " + show(original.items) + " items " + show(items) + " other " + show(other.items) + "\n")
}
