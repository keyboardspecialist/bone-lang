module programs.map_word_count

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

function words(arguments: borrow List<Text>) -> List<Text>
effects { pure }
{
    var out: List<Text> = []
    for i in 0 .. length(arguments) {
        match get(arguments, i) {
            some(word) => { out += [word] }
            none => { out += [""] }
        }
    }
    return out
}

function counted(words: List<Text>) -> Map<Text, Int64>
effects { pure }
ensures {
    sum (_, n) in result { n } == length(words)
    all (word, n) in result { n == count w in words { w == word } }
    all w in words { get(result, w) != Option.none }
}
{
    var counts: Map<Text, Int64> = [:]
    for word in words {
        match get(counts, word) {
            some(n) => { counts[word] = n + 1 }
            none => { counts[word] = 1 }
        }
    }
    return counts
}

// The most frequent word; the first one seen wins a tie.
function most_frequent(counts: Map<Text, Int64>) -> Text
effects { pure }
requires { length(counts) > 0 }
ensures { all (_, n) in counts { n <= counts[result] } }
{
    var best = ""
    var best_count = 0
    for (word, n) in counts {
        if n > best_count {
            best = word
            best_count = n
        }
    }
    return best
}

@entry
public function launch(console: capability Console, arguments: List<Text>) -> Int64
effects { console.write<console> }
{
    let counts = counted(words(arguments))
    for (word, n) in counts {
        console.write(word + " " + to_text(n) + "\n")
    }
    console.write("distinct: " + to_text(length(counts)) + "\n")
    console.write("most frequent: " + most_frequent(counts) + "\n")
    return length(counts)
}
