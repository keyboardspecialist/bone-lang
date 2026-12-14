module programs.text_argument_summary

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

record Summary {
    first: Text,
    last: Text,
    longest: Text,
    characters: Int64,
    numbers: Int64,
    sum: Int64,
}

// Folds one argument into the summary.
function add(summary: inout Summary, text: Text, is_first: Bool) -> () effects { pure } {
    if is_first || text < summary.first { summary.first = text }
    if is_first || text > summary.last { summary.last = text }
    if length(text) > length(summary.longest) { summary.longest = text }
    summary.characters += length(text)
    match to_int(text) {
        some(value) => {
            summary.numbers += 1
            summary.sum += value
        }
        none => { }
    }
}

@entry
public function launch(console: capability Console, arguments: List<Text>) -> ()
effects {
    console.write<console>
}
{
    var summary = Summary { first = "", last = "", longest = "", characters = 0, numbers = 0, sum = 0 }
    var index = 0
    let count = length(arguments)
    while index < count decreases { count - index } {
        match get(arguments, index) {
            some(text) => add(summary, text, index == 0)
            none => { }
        }
        index += 1
    }
    console.write("first: " + summary.first + "\n")
    console.write("last: " + summary.last + "\n")
    console.write("longest: " + summary.longest + "\n")
    console.write("characters: " + to_text(summary.characters) + "\n")
    console.write("numbers: " + to_text(summary.numbers) + ", sum " + to_text(summary.sum) + "\n")
}
