module programs.for_break_continue

// break leaves the innermost loop; continue goes on with its next element.

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    for i in 0 .. 10 {
        if i == 6 { break }
        if i % 2 == 0 { continue }
        console.write(to_text(i) + " ")
    }
    console.write("\n")
    for word in ["keep", "skip", "keep", "stop", "never"] {
        if word == "skip" { continue }
        if word == "stop" { break }
        console.write(word + " ")
    }
    console.write("\n")
    // break in the inner loop only leaves the inner loop.
    for i in 0 .. 3 {
        for j in 0 .. 3 {
            if j > i { break }
            console.write(to_text(i) + to_text(j) + " ")
        }
        console.write("| ")
    }
    console.write("\n")
    // continue inside a nested block of the body.
    var total = 0
    for x in [1, -2, 3, -4, 5] {
        if x < 0 {
            total += 1000
            continue
        } else {
            total += x
        }
        total += 10
    }
    console.write(to_text(total) + "\n")
    // break as the last statement of a match arm block.
    for x in [Option.some(1), Option.none, Option.some(3)] {
        match x {
            some(value) => console.write(to_text(value) + " ")
            none => { break }
        }
    }
    console.write("\n")
    // A while loop inside a for: break leaves the while only.
    for i in 0 .. 3 {
        var n = 0
        while true decreases { 10 - n } {
            if n == i { break }
            n += 1
        }
        console.write(to_text(n) + " ")
    }
    console.write("\n")
}
