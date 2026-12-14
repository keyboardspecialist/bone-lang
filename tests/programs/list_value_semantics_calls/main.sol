module programs.list_value_semantics_calls

// Lists crossing calls: arguments, results, inout parameters and old(...)
// never share changes with another holder.

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

function show(xs: List<Int64>) -> Text effects { pure } {
    var out = "["
    for i in 0 .. length(xs) {
        if i > 0 { out += "," }
        out += to_text(xs[i])
    }
    return out + "]"
}

function identity<T>(value: T) -> T effects { pure } { return value }

// Changes its own copy of the argument.
function changed(xs: List<Int64>) -> List<Int64> effects { pure } {
    var mine = xs
    mine[0] = -1
    mine += [1000]
    return mine
}

// Returns the old value of an inout parameter after changing it.
function take_old(xs: inout List<Int64>) -> List<Int64> effects { pure } {
    let before = xs
    xs[0] = 9
    xs += [9]
    return before
}

// Returns the argument and a changed copy of it.
function split(xs: List<Int64>) -> (List<Int64>, List<Int64>) effects { pure } {
    var ys = xs
    ys[0] = 1
    return (xs, ys)
}

// Changes an inout list and returns a by-value argument the caller copied from it.
function swap_return(xs: inout List<Int64>, ys: List<Int64>) -> List<Int64> effects { pure } {
    xs[0] = 1000
    xs += [0]
    return ys
}

function wrap(xs: List<Int64>) -> List<List<Int64>> effects { pure } { return [xs, xs] }

function bump_all(xs: inout List<Int64>) -> () effects { pure }
ensures {
    length(xs) == length(old(xs))
    all i in 0 .. length(xs) { xs[i] == old(xs)[i] + 1 }
    old(xs)[0] + 1 == xs[0]
}
{
    for i in 0 .. length(xs) { xs[i] += 1 }
}

function doubled(xs: inout List<Int64>) -> () effects { pure }
ensures {
    length(xs) == 2 * length(old(xs))
    all i in 0 .. length(old(xs)) { xs[i] == old(xs)[i] && xs[i + length(old(xs))] == old(xs)[i] }
}
{
    xs += xs
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    var a = [1, 2]
    let c = changed(a)
    let same = identity(a)
    let shown = show
    a[1] = 20
    console.write("changed " + show(c) + " a " + show(a) + " identity " + shown(same) + "\n")
    let before = take_old(a)
    console.write("take_old " + show(before) + " a " + show(a) + "\n")
    let parts = split(a)
    a[2] = 0
    console.write("split " + show(parts.0) + show(parts.1) + " a " + show(a) + "\n")
    var e = [5, 6]
    let kept = e
    let returned = swap_return(e, kept)
    console.write("swap_return " + show(e) + show(kept) + show(returned) + "\n")
    var grid = wrap(e)
    grid[0][0] = 1
    e[1] = 2
    console.write("wrap " + show(grid[0]) + show(grid[1]) + " e " + show(e) + "\n")
    var z = [1, 2, 3]
    let z_before = z
    bump_all(z)
    doubled(z)
    console.write("contracts " + show(z) + " before " + show(z_before) + "\n")
}
