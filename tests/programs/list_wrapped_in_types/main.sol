module programs.list_wrapped_in_types

// A list as the underlying value of a refined or distinct type, as an error
// payload, and inside a generic inout parameter.

type NonEmpty = refined List<Int64> where length(self) > 0
type Ids = distinct List<Int64>

enum Problem {
    too_long(items: List<Int64>),
}

function short_length(xs: List<Int64>) -> Int64 effects { fails<Problem> } {
    if length(xs) > 2 { fail Problem.too_long(xs + [0]) }
    return length(xs)
}

function set_corner<T>(grid: inout List<List<T>>, value: T) -> () effects { pure } {
    grid[0][0] = value
}

function first(xs: NonEmpty) -> Int64 effects { pure } { return xs.value[0] }

/// The value main prints.
public function launch(which: Int64, a: Int64) -> Int64 effects { pure } {
    if which == 0 {
        var items: List<Int64> = []
        for i in 0 .. a { items += [i + 10] }
        return first(NonEmpty(items))
    }
    if which == 1 {
        var ids = Ids([1, 2])
        let raw = ids.value
        ids = Ids(raw + [a])
        var copy = ids.value
        copy[0] = 100
        return ids.value[0] * 1000 + length(ids.value) * 100 + copy[0] / 10 + raw[1]
    }
    if which == 2 {
        var xs: List<Int64> = []
        for i in 0 .. a { xs += [i] }
        return try short_length(xs) recover {
            too_long(items) => length(items) * 100 + items[length(items) - 1]
        }
    }
    var grid = [[a, 2], [3]]
    let before = grid
    set_corner(grid, 9)
    var words = [["x"]]
    set_corner(words, "y")
    return grid[0][0] * 100 + before[0][0] + length(words[0][0])
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, which: Int64, a: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(which, a)) + "\n")
    return 0
}
