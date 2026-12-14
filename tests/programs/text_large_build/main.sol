module programs.text_large_build

/// Builds a text of a couple of million bytes piece by piece, the way a
/// program builds its output. Each `+=` must cost in proportion to the piece
/// added, not to the text so far: at this size copying the text for every
/// piece is thousands of times more work, and more memory than a run has.

record Report {
    title: Text,
    body: Text,
}

function digits(count: Int64) -> Text
effects { pure }
{
    var out = ""
    for index in 0 .. count {
        out += "line "
        out += to_text(index % 1000)
        out += "\n"
    }
    return out
}

/// The same through a parameter the caller's text is passed into.
function fill(out: inout Text, count: Int64) -> ()
effects { pure }
{
    for index in 0 .. count {
        out += if index % 2 == 0 { "+" } else { "-" }
    }
}

/// A text held in a record, and one held in a list. (The Wasm back end
/// rebuilds such a text at each `+=`; only a text variable grows in place
/// there, so this part stays small.)
function held(count: Int64) -> Int64
effects { pure }
{
    var report = Report { title = "report", body = "" }
    var columns = ["", ""]
    for index in 0 .. count {
        report.body += "x"
        columns[index % 2] += "yz"
    }
    return length(report.body) + length(columns[0]) + 2 * length(columns[1])
}

/// A copy taken part way keeps what it had.
function kept(count: Int64) -> Int64
effects { pure }
{
    var out = ""
    for index in 0 .. count {
        out += "a"
    }
    let before = out
    for index in 0 .. count {
        out += "b"
    }
    let after = out
    out += "c"
    return length(before) + 2 * length(after) + 3 * length(out)
}

/// The value main prints.
public function launch(count: Int64) -> Int64
effects { pure }
{
    let lines = digits(count)
    var marks = "marks: "
    fill(marks, count)
    return (length(lines) + 3 * length(marks) + 5 * held(count / 100) + 7 * kept(count))
        % 1000003
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, count: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(count)) + "\n")
    return 0
}
