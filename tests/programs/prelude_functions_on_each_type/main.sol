module programs.prelude_functions_on_each_type

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

record Point { x: Int64, y: Int64 }

enum Color {
    red,
    green,
}

function describe<T>(value: Option<T>) -> Text effects { pure } {
    return match value {
        some(_) => "some"
        none => "none"
    }
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    // length: Text (characters), List, Map.
    console.write("length: " + to_text(length("")) + " " + to_text(length("héllo😀")) + " " + to_text(length([1, 2, 3]))
        + " " + to_text(length([[1], [2, 3]])) + " " + to_text(length(["a": 1, "b": 2])) + " " + to_text(length([Color.red: [1]])) + "\n")
    // get: List (by position), Map (by key), for several element types.
    let points = [Point { x = 1, y = 2 }]
    console.write("get list: " + describe(get(points, 0)) + " " + describe(get(points, 1)) + " " + describe(get(points, -1))
        + " " + describe(get(["a"], 0)) + " " + describe(get([[1]], 0)) + "\n")
    let colors = [Color.red: "warm", Color.green: "cool"]
    console.write("get map: " + describe(get(colors, Color.green)) + " " + describe(get(["a": 1], "b"))
        + " " + describe(get([Point { x = 0, y = 0 }: true], Point { x = 0, y = 0 })) + " " + describe(get([[1]: 0], [1])) + "\n")
    match get(colors, Color.red) {
        some(text) => console.write("red is " + text + "\n")
        none => console.write("red is missing\n")
    }
    match get([5, 6, 7], 2) {
        some(n) => console.write("third is " + to_text(n) + "\n")
        none => console.write("no third\n")
    }
    // remove and keys on maps of several key and value types.
    let by_point = [Point { x = 1, y = 1 }: "a", Point { x = 2, y = 2 }: "b"]
    let fewer = remove(by_point, Point { x = 1, y = 1 })
    let point_keys = keys(fewer)
    console.write("remove/keys: " + to_text(length(fewer)) + " " + to_text(point_keys[0].x) + " " + to_text(length(keys(colors)))
        + " " + to_text(length(remove(colors, Color.red))) + " " + to_text(length(keys(remove(["x": [1]], "x")))) + "\n")
    let int_keys = keys([3: true, 1: false, 2: true])
    console.write("int keys: " + to_text(int_keys[0]) + to_text(int_keys[1]) + to_text(int_keys[2]) + "\n")
    // to_text and to_int.
    console.write("to_text: " + to_text(0) + " " + to_text(-42) + " " + to_text(9223372036854775807) + " " + to_text(-9223372036854775807 - 1) + "\n")
    console.write("to_int: " + describe(to_int("12")) + " " + describe(to_int("-0")) + " " + describe(to_int("+1")) + " " + describe(to_int(""))
        + " " + describe(to_int("9223372036854775808")) + " " + describe(to_int("-9223372036854775808")) + " " + describe(to_int("1 ")) + "\n")
}
