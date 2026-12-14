module programs.index_places

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

record Item { name: Text, count: Int64 }
record Order { id: Int64, items: List<Item> }

enum Payload {
    nothing,
    numbers(values: List<Int64>),
}

function show(xs: List<Int64>) -> Text effects { pure } {
    var out = "["
    for i in 0 .. length(xs) {
        if i > 0 { out += "," }
        out += to_text(xs[i])
    }
    return out + "]"
}

function items(order: Order) -> Text effects { pure } {
    var out = ""
    for item in order.items { out += item.name + "=" + to_text(item.count) + " " }
    return out
}

function second(payload: Payload) -> Int64 effects { pure } {
    return match payload {
        numbers(values) => values[1]
        nothing => -1
    }
}

// An inout parameter is a root for every kind of place.
function restock(order: inout Order, index: Int64, extra: Int64) -> () effects { pure } {
    order.items[index].count += extra
    order.items[index].name = order.items[index].name + "+"
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    var xs = [1, 2, 3]
    xs[0] = 10
    xs[1] += 5
    xs[2] -= 1
    xs[2] *= 7
    console.write("xs: " + show(xs) + "\n")
    var grid = [[0, 0, 0], [0, 0, 0]]
    for r in 0 .. 2 {
        for c in 0 .. 3 { grid[r][c] = r * 10 + c }
    }
    grid[1][2] += 100
    console.write("grid: " + show(grid[0]) + show(grid[1]) + "\n")
    var order = Order { id = 7, items = [Item { name = "pear", count = 1 }, Item { name = "fig", count = 2 }] }
    order.items[1].count += 1
    order.items[0].name = "apple"
    order.items[0] = Item { name = order.items[0].name, count = 40 }
    restock(order, 1, 10)
    console.write("order: " + items(order) + "\n")
    // A list inside a tuple.
    var pair = ([1, 2], "label")
    pair.0[1] = 20
    pair.0 += [30]
    console.write("tuple: " + show(pair.0) + " " + pair.1 + "\n")
    // A list inside an enum payload: read through match; change by rebuilding.
    var payload = Payload.numbers([5, 6, 7])
    console.write("payload second: " + to_text(second(payload)))
    payload = match payload {
        numbers(values) => {
            var changed = values
            changed[1] = 60
            Payload.numbers(changed)
        }
        nothing => Payload.nothing
    }
    console.write(" then " + to_text(second(payload)) + " nothing " + to_text(second(Payload.nothing)) + "\n")
    // A list of tuples and a list of lists of records.
    var points = [(1, 2), (3, 4)]
    points[1] = (points[1].1, points[1].0)
    console.write("points: " + to_text(points[1].0) + "," + to_text(points[1].1) + "\n")
    var shelves = [[Item { name = "a", count = 1 }], [Item { name = "b", count = 2 }]]
    shelves[1][0].count *= 21
    console.write("shelves: " + to_text(shelves[1][0].count) + " " + to_text(shelves[0][0].count) + "\n")
}
