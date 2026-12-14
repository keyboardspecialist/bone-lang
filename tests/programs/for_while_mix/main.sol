module programs.for_while_mix

// A for loop inside a while loop and a while loop (with decreases) inside a
// for loop. Collatz step counts for start .. start + count.

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Configuration {
    function read(key: Text) -> Option<Text> effects { configuration.read<Self> }
}

function setting(configuration: borrow capability Configuration, key: Text, otherwise: Int64)
-> Int64 effects { configuration.read<configuration> }
{
    return match configuration.read(key) {
        some(text) => match to_int(text) {
            some(value) => value
            none => otherwise
        }
        none => otherwise
    }
}

// Steps to reach 1, giving up after 1000.
function steps(start: Int64) -> Int64 effects { pure } {
    var n = start
    var taken = 0
    while n > 1 && taken < 1000 decreases { 1000 - taken } {
        if n % 2 == 0 { n = n / 2 } else { n = 3 * n + 1 }
        taken += 1
    }
    return taken
}

@entry
public function launch(console: capability Console, configuration: capability Configuration) -> ()
effects { console.write<console>, configuration.read<configuration> }
{
    let start = setting(configuration, "start", 1)
    let count = setting(configuration, "count", 5)
    for n in start .. start + count {
        var x = n
        var trace = ""
        while x > 1 && length(trace) < 40 decreases { 40 - length(trace) } {
            trace += "."
            if x % 2 == 0 { x = x / 2 } else { x = 3 * x + 1 }
        }
        console.write(to_text(n) + " " + to_text(steps(n)) + " " + trace + "\n")
    }
    // A for loop inside a while loop, over a list the while loop shrinks.
    var rows = [[1, 2, 3], [4, 5], [6]]
    var round = 0
    while length(rows) > 0 decreases { length(rows) } {
        var line = to_text(round) + ":"
        for row in rows {
            for x in row { line += " " + to_text(x) }
            line += " |"
        }
        console.write(line + "\n")
        var rest: List<List<Int64>> = []
        for i in 1 .. length(rows) { rest += [rows[i]] }
        rows = rest
        round += 1
    }
}
