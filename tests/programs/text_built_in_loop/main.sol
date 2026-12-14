module programs.text_built_in_loop

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Configuration {
    function read(key: Text) -> Option<Text> effects { configuration.read<Self> }
}

// "1, 2, ..., count" built one piece at a time.
function counting(count: Int64) -> Text effects { pure }
requires { count >= 0 }
{
    var text = ""
    var next = 1
    while next <= count decreases { count - next + 1 } {
        if next > 1 { text += ", " }
        text += to_text(next)
        next += 1
    }
    return text
}

// piece repeated times times, by doubling.
function repeat(piece: Text, times: Int64) -> Text effects { pure }
requires { times >= 0 }
ensures { length(result) == length(piece) * times }
{
    var result = ""
    var doubled = piece
    var left = times
    while left > 0 decreases { left } {
        if left % 2 == 1 { result += doubled }
        doubled = doubled + doubled
        left = left / 2
    }
    return result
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

@entry
public function launch(console: capability Console, configuration: capability Configuration) -> ()
effects { console.write<console>, configuration.read<configuration> }
{
    let count = setting(configuration, "count", 5)
    let times = setting(configuration, "times", 3)
    console.write("[" + counting(count) + "]\n")
    let line = repeat("ab😀", times)
    if times <= 10 { console.write(line + "\n") }
    console.write(to_text(length(line)) + " characters\n")
}
