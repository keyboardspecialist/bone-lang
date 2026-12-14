module programs.quantifier_sorted_insert

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Arguments {
    function count() -> Int64 effects { process.arguments.count<Self> }
    function get(index: Int64) -> Option<Text> effects { process.arguments.get<Self> }
}

function sorted(xs: List<Int64>) -> Bool effects { pure } {
    return all i in 1 .. length(xs) { xs[i - 1] <= xs[i] }
}

function insert(xs: List<Int64>, x: Int64) -> List<Int64>
effects { pure }
requires { sorted(xs) }
ensures {
    sorted(result)
    length(result) == length(xs) + 1
    any y in result { y == x }
}
{
    var out: List<Int64> = []
    var placed = false
    for y in xs {
        if !placed && x < y {
            out += [x]
            placed = true
        }
        out += [y]
    }
    if !placed { out += [x] }
    return out
}

// A deliberately buggy variant: a value not smaller than every element goes
// to the front instead of the end, so the result is not sorted.
function buggy_insert(xs: List<Int64>, x: Int64) -> List<Int64>
effects { pure }
requires { sorted(xs) }
ensures {
    sorted(result)
    length(result) == length(xs) + 1
    any y in result { y == x }
}
{
    var out: List<Int64> = []
    var placed = false
    for y in xs {
        if !placed && x < y {
            out += [x]
            placed = true
        }
        out += [y]
    }
    if !placed { out = [x] + out }
    return out
}

function show(xs: List<Int64>) -> Text effects { pure } {
    var out = ""
    for x in xs { out += to_text(x) + " " }
    return out
}

@entry
public function launch(console: capability Console, arguments: capability Arguments) -> ()
effects { console.write<console> process.arguments.count<arguments> process.arguments.get<arguments> }
{
    // Arguments: a mode word, then integers.
    let mode = match arguments.get(0) {
        some(text) => text
        none => "sort"
    }
    var numbers: List<Int64> = []
    for i in 1 .. arguments.count() {
        match arguments.get(i) {
            some(text) => match to_int(text) {
                some(n) => { numbers += [n] }
                none => {}
            }
            none => {}
        }
    }
    if mode == "sort" {
        var xs: List<Int64> = []
        for n in numbers {
            xs = insert(xs, n)
        }
        console.write(show(xs) + "\n")
    }
    if mode == "unsorted" {
        // Insert into the arguments as given: the precondition is checked.
        console.write(show(insert(numbers, 0)) + "\n")
    }
    if mode == "buggy" {
        var xs: List<Int64> = []
        for n in numbers {
            xs = buggy_insert(xs, n)
            console.write(show(xs) + "\n")
        }
    }
}
