module programs.collections_group_words_by_length

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Arguments {
    function count() -> Int64 effects { process.arguments.count<Self> }
    function get(index: Int64) -> Option<Text> effects { process.arguments.get<Self> }
}

function grouped(words: List<Text>) -> Map<Int64, List<Text>>
effects { pure }
ensures {
    sum (_, group) in result { length(group) } == length(words)
    all (size, group) in result { all w in group { length(w) == size } }
    all w in words { any v in result[length(w)] { v == w } }
}
{
    var groups: Map<Int64, List<Text>> = [:]
    for w in words {
        let size = length(w)
        match get(groups, size) {
            some(_) => { groups[size] += [w] }
            none => { groups[size] = [w] }
        }
    }
    return groups
}

// A deliberately wrong version: it drops words that are already in their group.
function grouped_distinct(words: List<Text>) -> Map<Int64, List<Text>>
effects { pure }
ensures { sum (_, group) in result { length(group) } == length(words) }
{
    var groups: Map<Int64, List<Text>> = [:]
    for w in words {
        let size = length(w)
        if get(groups, size) == Option.none { groups[size] = [] }
        if !(any v in groups[size] { v == w }) { groups[size] += [w] }
    }
    return groups
}

@entry
public function launch(console: capability Console, arguments: capability Arguments) -> ()
effects { console.write<console> process.arguments.count<arguments> process.arguments.get<arguments> }
{
    var words: List<Text> = []
    var unique_only = false
    for i in 0 .. arguments.count() {
        match arguments.get(i) {
            some(word) => {
                if word == "--distinct" { unique_only = true } else { words += [word] }
            }
            none => {}
        }
    }
    let groups = if unique_only { grouped_distinct(words) } else { grouped(words) }
    for (size, group) in groups {
        var line = to_text(size) + ":"
        for w in group { line += " " + w }
        console.write(line + "\n")
    }
    let longest = sum (size, _) in groups { if all (other, _) in groups { other <= size } { size } else { 0 } }
    console.write("longest " + to_text(longest) + ", groups " + to_text(length(groups)) + "\n")
}
