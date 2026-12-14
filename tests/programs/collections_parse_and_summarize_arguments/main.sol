module programs.collections_parse_and_summarize_arguments

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Arguments {
    function count() -> Int64 effects { process.arguments.count<Self> }
    function get(index: Int64) -> Option<Text> effects { process.arguments.get<Self> }
}

record Summary { count: Int64, total: Int64, smallest: Int64, largest: Int64, rejected: List<Text> }

function summarized(numbers: List<Int64>, rejected: List<Text>) -> Summary
effects { pure }
requires { length(numbers) > 0 }
ensures {
    result.count == length(numbers)
    result.total == sum n in numbers { n }
    all n in numbers { result.smallest <= n && n <= result.largest }
    result.rejected == rejected
}
{
    var smallest = numbers[0]
    var largest = numbers[0]
    for n in numbers {
        if n < smallest { smallest = n }
        if n > largest { largest = n }
    }
    return Summary {
        count = length(numbers),
        total = sum n in numbers { n },
        smallest = smallest,
        largest = largest,
        rejected = rejected,
    }
}

@entry
public function launch(console: capability Console, arguments: capability Arguments) -> Int64
effects { console.write<console> process.arguments.count<arguments> process.arguments.get<arguments> }
{
    var numbers: List<Int64> = []
    var rejected: List<Text> = []
    for i in 0 .. arguments.count() {
        let text = match arguments.get(i) {
            some(t) => t
            none => ""
        }
        match to_int(text) {
            some(n) => { numbers += [n] }
            none => { rejected += [text] }
        }
    }
    let summary = summarized(numbers, rejected)
    console.write(to_text(summary.count) + " numbers, total " + to_text(summary.total) + ", from " + to_text(summary.smallest)
        + " to " + to_text(summary.largest) + "\n")
    // How often each number occurs, in order of first occurrence.
    var occurrences: Map<Int64, Int64> = [:]
    for n in numbers {
        if get(occurrences, n) == Option.none { occurrences[n] = 0 }
        occurrences[n] += 1
    }
    for (n, times) in occurrences {
        if times > 1 { console.write(to_text(n) + " occurs " + to_text(times) + " times\n") }
    }
    for text in summary.rejected { console.write("not a number: '" + text + "'\n") }
    return length(summary.rejected)
}
