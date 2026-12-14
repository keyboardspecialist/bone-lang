module programs.collections_grade_statistics

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Configuration {
    function read(key: Text) -> Option<Text> effects { configuration.read<Self> }
}

record Stats { lowest: Int64, highest: Int64, mean: Int64, passed: Int64 }

function statistics(scores: List<Int64>, pass_mark: Int64) -> Stats
effects { pure }
requires {
    length(scores) > 0
    all s in scores { s >= 0 && s <= 100 }
}
ensures {
    all s in scores { result.lowest <= s && s <= result.highest }
    any s in scores { s == result.lowest }
    any s in scores { s == result.highest }
    result.lowest <= result.mean && result.mean <= result.highest
    result.passed == count s in scores { s >= pass_mark }
}
{
    var lowest = scores[0]
    var highest = scores[0]
    for s in scores {
        if s < lowest { lowest = s }
        if s > highest { highest = s }
    }
    return Stats {
        lowest = lowest,
        highest = highest,
        mean = (sum s in scores { s }) / length(scores),
        passed = count s in scores { s >= pass_mark },
    }
}

function letter(score: Int64) -> Text effects { pure } {
    if score >= 90 { return "A" }
    if score >= 80 { return "B" }
    if score >= 70 { return "C" }
    return "F"
}

// How many students got each letter, letters in the order first seen.
function distribution(students: Map<Text, List<Int64>>) -> Map<Text, Int64>
effects { pure }
ensures { sum (_, n) in result { n } == length(students) }
{
    var out: Map<Text, Int64> = [:]
    for (_, scores) in students {
        let grade = letter(statistics(scores, 0).mean)
        match get(out, grade) {
            some(n) => { out[grade] = n + 1 }
            none => { out[grade] = 1 }
        }
    }
    return out
}

@entry
public function launch(console: capability Console, configuration: capability Configuration) -> ()
effects { console.write<console>, configuration.read<configuration> }
{
    var students = [
        "ada": [95, 88, 92],
        "ben": [72, 65, 80],
        "cy": [55, 61, 48],
        "di": [85, 91, 79],
    ]
    match configuration.read("extra") {
        some(text) => match to_int(text) {
            some(score) => { students["ben"] += [score] }
            none => { students["eve"] = [] }
        }
        none => {}
    }
    for (name, scores) in students {
        let stats = statistics(scores, 60)
        console.write(name + ": low " + to_text(stats.lowest) + ", high " + to_text(stats.highest)
            + ", mean " + to_text(stats.mean) + " (" + letter(stats.mean) + "), passed " + to_text(stats.passed)
            + " of " + to_text(length(scores)) + "\n")
    }
    for (grade, n) in distribution(students) {
        console.write(grade + ": " + to_text(n) + "\n")
    }
    let everyone = sum (_, scores) in students { length(scores) }
    let honors = count (_, scores) in students { all s in scores { s >= 79 } }
    console.write(to_text(everyone) + " scores, " + to_text(honors) + " with honors\n")
}
