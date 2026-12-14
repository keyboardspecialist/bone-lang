module programs.for_diverge_and_step_limit

// In a function that declares diverge, a while loop inside a for loop needs
// no decreases. A for loop over the whole Int64 range ends by construction,
// but the interpreter's step limit still stops a run that takes too long.

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Configuration {
    function read(key: Text) -> Option<Text> effects { configuration.read<Self> }
}

function search(limit: Int64) -> Int64 effects { diverge } {
    var found = 0
    for start in 1 .. limit {
        var n = start
        var steps = 0
        while n != 1 {
            if n % 2 == 0 { n = n / 2 } else { n = 3 * n + 1 }
            steps += 1
        }
        if steps > found { found = steps }
    }
    return found
}

function count_all() -> Int64 effects { pure } {
    var total = 0
    for _ in -9223372036854775807 - 1 .. 9223372036854775807 { total += 1 }
    return total
}

@entry
public function launch(console: capability Console, configuration: capability Configuration) -> ()
effects { console.write<console>, configuration.read<configuration>, diverge }
{
    let limit = match configuration.read("limit") {
        some(text) => match to_int(text) {
            some(value) => value
            none => 0
        }
        none => 0
    }
    if limit > 0 {
        console.write("longest below " + to_text(limit) + ": " + to_text(search(limit)) + "\n")
    } else {
        console.write("counting\n")
        console.write(to_text(count_all()) + "\n")
    }
}
