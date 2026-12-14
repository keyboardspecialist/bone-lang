module programs.text_in_data

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

record Person {
    first: Text,
    last: Text,
}

enum Message {
    greeting(to: Person),
    note(subject: Text, body: Text),
    blank,
}

record Box<T> {
    item: T,
}

function full_name(person: Person) -> Text effects { pure } {
    return person.first + " " + person.last
}

function render(message: Message) -> Text effects { pure } {
    return match message {
        greeting(to) if length(to.first) > 5 => "Dear " + full_name(to)
        greeting(to) => "Hi " + to.first
        note(subject, body) if body == "" => subject + " (empty)"
        note(subject, body) => subject + ": " + body
        blank => ""
    }
}

// The alphabetically first of two people, by last name then first name.
function first_of(a: Person, b: Person) -> Person effects { pure } {
    if a.last < b.last { return a }
    if a.last > b.last { return b }
    if a.first <= b.first { return a }
    return b
}

function swap(pair: (Text, Text)) -> (Text, Text) effects { pure } {
    return (pair.1, pair.0)
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    let ada = Person { first = "Ada", last = "Lovelace" }
    let grace = Person { first = "Grace", last = "Hopper" }
    let alan = Person { first = "Alan", last = "Turing" }
    let edsger = Person { first = "Edsger", last = "Dijkstra" }
    console.write(render(Message.greeting(ada)) + "\n")
    console.write(render(Message.greeting(edsger)) + "\n")
    console.write(render(Message.note("todo", "")) + "\n")
    console.write(render(Message.note("todo", "write tests")) + "\n")
    console.write("[" + render(Message.blank) + "]\n")
    console.write(full_name(first_of(first_of(ada, grace), first_of(alan, edsger))) + "\n")

    // Records and tuples holding text compare by content.
    let built = Person { first = "Gr" + "ace", last = "Hop" + "per" }
    if built == grace { console.write("equal records\n") }
    if Message.note("a", "b") != Message.note("a", "c") { console.write("payloads differ\n") }
    let pair = swap(("left", "right"))
    console.write(pair.0 + "|" + pair.1 + "\n")
    if swap(pair) == ("left", "right") { console.write("swapped back\n") }

    let boxed = Box<Text> { item = "boxed" }
    let maybe: Option<Text> = Option.some(boxed.item + "!")
    match maybe {
        some(text) => console.write(text + " " + to_text(length(text)) + "\n")
        none => console.write("none\n")
    }
}
