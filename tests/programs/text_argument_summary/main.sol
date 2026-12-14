module programs.text_argument_summary

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Arguments {
    function count() -> Int64 effects { process.arguments.count<Self> }
    function get(index: Int64) -> Option<Text> effects { process.arguments.get<Self> }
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
public function launch(console: capability Console, arguments: capability Arguments) -> ()
effects {
    console.write<console>
    process.arguments.count<arguments>
    process.arguments.get<arguments>
}
{
    var summary = Summary { first = "", last = "", longest = "", characters = 0, numbers = 0, sum = 0 }
    var index = 0
    let count = arguments.count()
    while index < count decreases { count - index } {
        match arguments.get(index) {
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
