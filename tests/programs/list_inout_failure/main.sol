module programs.list_inout_failure

// A function that changes an inout list and then fails leaves the caller's
// list as it was before the call; a call that succeeds keeps every change.

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

enum Problem {
    too_big(at: Int64),
}

record State { values: List<Int64>, name: Text }

function total(xs: List<Int64>) -> Int64 effects { pure } {
    var sum = 0
    for x in xs { sum += x }
    return sum
}

function double_all(xs: inout List<Int64>, limit: Int64) -> () effects { fails<Problem> } {
    for i in 0 .. length(xs) {
        xs[i] *= 2
        if xs[i] > limit { fail Problem.too_big(i) }
    }
    xs += [0]
}

function outer(state: inout State, limit: Int64) -> () effects { fails<Problem> } {
    state.values[0] = 1000
    try double_all(state.values, limit)
    state.name = "done"
}

// Changes the list, then recovers from a failure that undid the callee's changes.
function first_failure(xs: inout List<Int64>) -> Int64 effects { pure } {
    xs[0] = 77
    try double_all(xs, 100) recover {
        too_big(at) => { return at }
    }
    return -1
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    var xs: List<Int64> = []
    for i in 0 .. 100 { xs += [i] }
    let before = xs
    try double_all(xs, 150) recover {
        too_big(at) => console.write("failed at " + to_text(at) + "\n")
    }
    console.write(to_text(total(xs)) + " " + to_text(length(xs)) + " unchanged " + to_text(if xs == before { 1 } else { 0 }) + "\n")
    try double_all(xs, 1000) recover {
        too_big(at) => console.write("failed at " + to_text(at) + "\n")
    }
    console.write(to_text(total(xs)) + " " + to_text(length(xs)) + " before " + to_text(total(before)) + "\n")
    var state = State { values = [1, 2, 3], name = "start" }
    try outer(state, 10) recover {
        too_big(at) => console.write("outer failed at " + to_text(at) + "\n")
    }
    console.write(state.name + " " + to_text(total(state.values)) + "\n")
    try outer(state, 10000) recover {
        too_big(at) => console.write("outer failed at " + to_text(at) + "\n")
    }
    console.write(state.name + " " + to_text(total(state.values)) + "\n")
    var ys = [1, 2, 3]
    let at = first_failure(ys)
    console.write(to_text(at) + " " + to_text(total(ys)) + " " + to_text(ys[0]) + "\n")
}
