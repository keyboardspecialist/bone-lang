module programs.text_append_places

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

record Log {
    title: Text,
    lines: Int64,
    body: Text,
}

function append_line(log: inout Log, line: Text) -> () effects { pure }
ensures {
    log.lines == old(log.lines) + 1
    length(log.body) == old(length(log.body)) + length(line) + 1
}
{
    log.body += line
    log.body += "\n"
    log.lines += 1
}

function shout(text: inout Text) -> () effects { pure } {
    text += "!"
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    var greeting = "hello"
    greeting += ", "
    greeting += "world"
    shout(greeting)
    shout(greeting)
    console.write(greeting + "\n")

    // A copy taken before an append keeps its old value.
    let before = greeting
    greeting += "?"
    console.write(before + " / " + greeting + "\n")

    var log = Log { title = "log", lines = 0, body = "" }
    let empty = log
    append_line(log, "first")
    append_line(log, "")
    append_line(log, "thïrd")
    log.title += " (" + to_text(log.lines) + ")"
    console.write(log.title + "\n" + log.body)
    if empty.body == "" && empty.title == "log" { console.write("copy unchanged\n") }

    var pair = ("left", "right")
    pair.0 += "-" + pair.1
    pair.1 += ""
    console.write(pair.0 + " " + pair.1 + "\n")
}
