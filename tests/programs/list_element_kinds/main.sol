module programs.list_element_kinds

// Lists of every kind of data: records, enums, tuples, text, Option,
// distinct and refined values, and lists of them.

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

type UserId = distinct Int64
type Percent = refined Int64 where self >= 0 && self <= 100

record User { id: UserId, name: Text }

enum Shape {
    dot,
    square(side: Int64),
    rect(width: Int64, height: Int64),
}

function area(shape: Shape) -> Int64 effects { pure } {
    return match shape {
        dot => 0
        square(side) => side * side
        rect(width, height) => width * height
    }
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    var users = [User { id = UserId(1), name = "ann" }, User { id = UserId(2), name = "bo" }]
    users += [User { id = UserId(3), name = "cy" }]
    users[1].name = "bob"
    var names = ""
    for user in users { names += to_text(user.id.value) + ":" + user.name + " " }
    console.write("records " + names + "\n")
    var shapes = [Shape.dot, Shape.square(3), Shape.rect(2, 5)]
    shapes[0] = Shape.square(1)
    var areas = 0
    for shape in shapes { areas += area(shape) }
    console.write("enums " + to_text(areas) + "\n")
    var pairs = [(1, "one"), (2, "two")]
    pairs[0] = (10, pairs[0].1 + "!")
    console.write("tuples " + to_text(pairs[0].0) + pairs[0].1 + " " + to_text(pairs[1].0) + pairs[1].1 + "\n")
    var texts = ["", "é", "日本"]
    texts[0] += "a"
    var characters = 0
    for text in texts { characters += length(text) }
    console.write("texts " + texts[0] + texts[1] + texts[2] + " " + to_text(characters) + "\n")
    let options = [Option.some(5), Option.none, Option.some(-5)]
    var present = 0
    for option in options {
        match option {
            some(value) => { present += value + 100 }
            none => { present += 1 }
        }
    }
    console.write("options " + to_text(present) + "\n")
    var ids = [UserId(7), UserId(8)]
    ids[0] = UserId(ids[1].value * 10)
    console.write("distinct " + to_text(ids[0].value) + " " + to_text(ids[1].value) + "\n")
    var marks = [Percent(10), Percent(90)]
    marks += [Percent(marks[0].value + marks[1].value)]
    console.write("refined " + to_text(marks[2].value) + " " + to_text(length(marks)) + "\n")
    let grid_of_texts = [["a", "b"], ["c"]]
    console.write("nested " + grid_of_texts[0][1] + grid_of_texts[1][0] + "\n")
    let maybe_lists: List<Option<List<Int64>>> = [Option.none, Option.some([4, 5])]
    match maybe_lists[1] {
        some(inner) => console.write("option of list " + to_text(inner[1]) + "\n")
        none => console.write("none\n")
    }
}
