module programs.for_generic_functions

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

record Point { x: Int64, y: Int64 }

function occurrences<T>(xs: List<T>, wanted: T) -> Int64 effects { pure } {
    var found = 0
    for x in xs {
        if x == wanted { found += 1 }
    }
    return found
}

function index_of<T>(xs: List<T>, wanted: T) -> Option<Int64> effects { pure } {
    for i in 0 .. length(xs) {
        if xs[i] == wanted { return Option.some(i) }
    }
    return Option.none
}

function flatten<T>(xss: List<List<T>>) -> List<T> effects { pure } {
    var out: List<T> = []
    for xs in xss {
        for x in xs { out += [x] }
    }
    return out
}

function distinct_values<T>(xs: List<T>) -> List<T> effects { pure } {
    var out: List<T> = []
    for x in xs {
        if occurrences(out, x) == 0 { out += [x] }
    }
    return out
}

function where_is<T>(xs: List<T>, wanted: T) -> Text effects { pure } {
    return match index_of(xs, wanted) {
        some(at) => to_text(at)
        none => "none"
    }
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    let numbers = [3, 1, 3, 2, 3]
    let words = ["b", "a", "b"]
    let points = [Point { x = 1, y = 1 }, Point { x = 0, y = 2 }, Point { x = 1, y = 1 }]
    console.write("occurrences " + to_text(occurrences(numbers, 3)) + " " + to_text(occurrences(words, "b")) + " " + to_text(occurrences(points, Point { x = 1, y = 1 })) + "\n")
    console.write("index_of " + where_is(numbers, 2) + " " + where_is(words, "c") + " " + where_is(points, Point { x = 0, y = 2 }) + "\n")
    let flat = flatten([[1, 2], [], [3]])
    let flat_words = flatten([["x"], ["y", "z"]])
    console.write("flatten " + to_text(length(flat)) + " " + flat_words[2] + "\n")
    let unique = distinct_values(numbers)
    let unique_lists = distinct_values([[1], [1], [], [1, 1], []])
    console.write("distinct " + to_text(length(unique)) + " " + to_text(unique[2]) + " " + to_text(length(unique_lists)) + "\n")
    let empty: List<Text> = []
    console.write("empty " + to_text(occurrences(empty, "a")) + " " + where_is(empty, "a") + " " + to_text(length(flatten([empty, empty]))) + "\n")
}
