module programs.list_generic_functions

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

record Point { x: Int64, y: Int64 }

function reversed<T>(xs: List<T>) -> List<T> effects { pure }
ensures { length(result) == length(xs) }
{
    var out: List<T> = []
    for i in 0 .. length(xs) {
        out += [xs[length(xs) - 1 - i]]
    }
    return out
}

function repeated<T>(value: T, times: Int64) -> List<T> effects { pure } {
    var out: List<T> = []
    for _ in 0 .. times { out += [value] }
    return out
}

function contains<T>(xs: List<T>, wanted: T) -> Bool effects { pure } {
    return any x in xs { x == wanted }
}

function last<T>(xs: List<T>) -> Option<T> effects { pure } {
    return get(xs, length(xs) - 1)
}

function set_all<T>(xs: inout List<T>, value: T) -> () effects { pure } {
    for i in 0 .. length(xs) { xs[i] = value }
}

function pairs<A, B>(left: List<A>, right: List<B>) -> List<(A, B)> effects { pure }
requires { length(left) == length(right) }
{
    var out: List<(A, B)> = []
    for i in 0 .. length(left) { out += [(left[i], right[i])] }
    return out
}

function show(xs: List<Int64>) -> Text effects { pure } {
    var out = "["
    for i in 0 .. length(xs) {
        if i > 0 { out += "," }
        out += to_text(xs[i])
    }
    return out + "]"
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    let numbers = [1, 2, 3]
    console.write("reversed " + show(reversed(numbers)) + " " + reversed(["a", "b"])[0] + "\n")
    let empty: List<Text> = []
    console.write("empty reversed " + to_text(length(reversed(empty))) + "\n")
    let points = repeated(Point { x = 1, y = 2 }, 3)
    console.write("repeated " + to_text(length(points)) + " " + to_text(points[2].y) + " " + show(repeated(0, 0)) + "\n")
    let lists = repeated(numbers, 2)
    console.write("repeated lists " + show(lists[0] + lists[1]) + "\n")
    if contains(numbers, 2) && !contains(numbers, 5) && contains(["x"], "x") && contains(points, Point { x = 1, y = 2 }) {
        console.write("contains works\n")
    }
    match last(numbers) {
        some(value) => console.write("last " + to_text(value))
        none => console.write("last none")
    }
    match last(empty) {
        some(value) => console.write(" " + value + "\n")
        none => console.write(" none\n")
    }
    var copy = numbers
    set_all(copy, 9)
    var grid = [[1], [2]]
    set_all(grid, [0, 0])
    grid[1][1] = 5
    console.write("set_all " + show(copy) + show(numbers) + show(grid[0]) + show(grid[1]) + "\n")
    let zipped = pairs(numbers, ["a", "b", "c"])
    console.write("pairs " + to_text(zipped[2].0) + zipped[2].1 + "\n")
    let bad = pairs(numbers, ["a"])
}
