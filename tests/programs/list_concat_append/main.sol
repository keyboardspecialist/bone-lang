module programs.list_concat_append

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

record Basket { owner: Text, items: List<Text> }

function show(xs: List<Int64>) -> Text effects { pure } {
    var out = "["
    for i in 0 .. length(xs) {
        if i > 0 { out += "," }
        out += to_text(xs[i])
    }
    return out + "]"
}

function words(xs: List<Text>) -> Text effects { pure } {
    var out = ""
    for x in xs { out += x + ";" }
    return out
}

function append_twice(xs: inout List<Int64>, ys: List<Int64>) -> () effects { pure } {
    xs += ys
    xs += ys
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    let a = [1, 2]
    let b = [3]
    let joined = a + b + a
    console.write("a + b + a = " + show(joined) + " a = " + show(a) + " b = " + show(b) + "\n")
    let empty: List<Int64> = []
    console.write("with empty: " + show(empty + a) + show(a + empty) + show(empty + empty) + "\n")
    var xs = [5]
    xs += [6, 7]
    xs += []
    console.write("appended: " + show(xs) + "\n")
    // Appending a list to itself doubles it, each time from the value before.
    xs += xs
    console.write("xs += xs: " + show(xs) + "\n")
    xs = xs + xs
    console.write("xs = xs + xs: " + to_text(length(xs)) + "\n")
    // Appending to a list field of a record.
    var basket = Basket { owner = "ann", items = ["pear"] }
    basket.items += ["fig", "plum"]
    console.write("basket: " + words(basket.items) + "\n")
    // Appending to an element of a list of lists, and from another element.
    var grid = [[1], [2, 3]]
    grid[0] += [10]
    grid[1] += grid[0]
    grid += [grid[1]]
    console.write("grid: " + show(grid[0]) + show(grid[1]) + show(grid[2]) + "\n")
    // A right-hand side that itself changes the list: the old value is appended to.
    var ys = [1, 2]
    ys += {
        ys = [100]
        [3]
    }
    console.write("rhs replaced the list: " + show(ys) + "\n")
    var zs = [1]
    zs += {
        zs += [2]
        zs
    }
    console.write("rhs appended first: " + show(zs) + "\n")
    // Through an inout parameter.
    var ws = [0]
    append_twice(ws, [8, 9])
    console.write("inout: " + show(ws) + "\n")
    let texts = ["a"] + ["b", "c"]
    console.write("texts: " + words(texts) + "\n")
}
