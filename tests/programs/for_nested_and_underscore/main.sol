module programs.for_nested_and_underscore

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    // _ when the element is not needed, for ranges and lists.
    var stars = ""
    for _ in 0 .. 3 { stars += "*" }
    for _ in ["a", "b"] { stars += "+" }
    for _ in 2 .. 0 { stars += "never" }
    console.write(stars + "\n")
    // A multiplication table: the inner range depends on the outer variable.
    for i in 1 .. 4 {
        for j in 1 .. i + 1 { console.write(to_text(i * j) + " ") }
        console.write("\n")
    }
    // Nested loops reusing the same name in an inner scope.
    for x in [1, 2] {
        for x in [10, 20] { console.write(to_text(x) + " ") }
        console.write("outer " + to_text(x) + "\n")
    }
    // Three levels over a list of lists of lists.
    let cube = [[[1, 2], [3]], [[4]]]
    var path = ""
    for layer in cube {
        for line in layer {
            for x in line { path += to_text(x) }
            path += "|"
        }
        path += "/"
    }
    console.write(path + "\n")
    // The loop variable is a fresh binding each time: a let inside the body
    // does not carry over.
    var seen = 0
    for i in 0 .. 3 {
        let doubled = i * 2
        seen = seen * 10 + doubled
    }
    console.write(to_text(seen) + "\n")
}
