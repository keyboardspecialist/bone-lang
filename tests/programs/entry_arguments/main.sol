module programs.entry_arguments

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

record Point {
    x: Int64,
    y: Int64,
}

enum Shape {
    circle(radius: Int64),
    rectangle(width: Int64, height: Int64),
    dot,
}

type Count = refined Int64 where self >= 1 && self <= 10

function describe(shape: Shape) -> Text effects { pure } {
    return match shape {
        circle(radius) => "circle of radius " + to_text(radius)
        rectangle(width, height) => "rectangle " + to_text(width) + " by " + to_text(height)
        dot => "dot"
    }
}

function bracketed(words: List<Text>) -> Text effects { pure } {
    var out = ""
    for word in words { out += "[" + word + "]" }
    return out
}

function total(values: List<Int64>) -> Int64 effects { pure } {
    var sum = 0
    for value in values { sum += value }
    return sum
}

// The program arguments bind, in order, to every parameter except `console`,
// which the host supplies; `rest` takes whatever arguments are left. The
// program prints each input and returns how many were left over.
@entry
public function launch(
    console: capability Console,
    number: Int64,
    flag: Bool,
    name: Text,
    point: Point,
    shape: Shape,
    values: List<Int64>,
    prices: Map<Text, Int64>,
    nickname: Option<Text>,
    count: Count,
    rest: List<Text>,
) -> Int64
effects { console.write<console> } {
    console.write("number: " + to_text(number) + "\n")
    console.write("flag: " + (if flag { "yes" } else { "no" }) + "\n")
    console.write("name: [" + name + "] of length " + to_text(length(name)) + "\n")
    console.write("point: " + to_text(point.x) + ", " + to_text(point.y) + "\n")
    console.write("shape: " + describe(shape) + "\n")
    console.write("values: " + to_text(length(values)) + " adding up to " + to_text(total(values)) + "\n")
    let tea = match get(prices, "tea") {
        some(price) => to_text(price)
        none => "none"
    }
    console.write("prices: " + to_text(length(prices)) + ", tea " + tea + "\n")
    let shown = match nickname {
        some(text) => "[" + text + "]"
        none => "none"
    }
    console.write("nickname: " + shown + "\n")
    console.write("count: " + to_text(count.value) + "\n")
    console.write("rest: " + bracketed(rest) + "\n")
    return length(rest)
}
