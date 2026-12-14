module programs.literal_patterns

type Id = distinct Int64

function size(count: Int64) -> Text effects { pure } {
    return match count {
        0 => "none"
        1 => "one"
        -1 => "minus one"
        1_000 => "a thousand"
        _ if count < 0 => "negative"
        _ => "many"
    }
}

function command(word: Text) -> Int64 effects { pure } {
    return match word {
        "add" => 1
        "remove" => 2
        "größe" => 3
        "tab\tline\n" => 4
        "" => 5
        _ => 0
    }
}

function offset(count: Int64) -> Int64 effects { pure } {
    return match count {
        0 => count
        + (10
            - 1)
        -2 => 20
        -3 => { let base = 40
            base
            - 10 }
        _ => (count
            - 100)
    }
}

function first(value: Option<Int64>) -> Text effects { pure } {
    return match value {
        some(0) => "zero"
        some(n) => to_text(n)
        none => "nothing"
    }
}

function pair(value: (Int64, Text)) -> Int64 effects { pure } {
    return match value {
        (0, "x") => 1,
        (0, _) => 2,
        (_, "x") => 3
        _ => 4
    }
}

function special(id: Id) -> Bool effects { pure } {
    return match id.value {
        7 => true
        _ => false
    }
}

@entry
public function main(console: capability Console) -> Int64 effects { console.write<console> } {
    for count in [0, 1, -1, 1000, -5, 42] {
        console.write(size(count) + "\n")
    }
    console.write(to_text(offset(0)) + " " + to_text(offset(-2)) + " "
        + to_text(offset(-3)) + " " + to_text(offset(5)) + "\n")
    for word in ["add", "remove", "größe", "groesse", "tab\tline\n", "", "x"] {
        console.write(to_text(command(word)) + "\n")
    }
    console.write(first(Option.some(0)) + " " + first(Option.some(9)) + " "
        + first(Option.none) + "\n")
    console.write(to_text(pair((0, "x"))) + to_text(pair((0, "y")))
        + to_text(pair((5, "x"))) + to_text(pair((5, "y"))) + "\n")
    let found = Option.some(0)
    let word = "add"
    if found is some(0) && word is "add" && !(word is "remove") && 3 is 3 {
        console.write("tests hold\n")
    }
    if special(Id(7)) && !special(Id(8)) { console.write("special\n") }
    return 0
}
