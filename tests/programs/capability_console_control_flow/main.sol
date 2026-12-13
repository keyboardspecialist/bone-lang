module programs.capability_console_control_flow

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

function digit(value: Int64) -> Text effects { pure } {
    if value == 0 { return "0" }
    if value == 1 { return "1" }
    if value == 2 { return "2" }
    return "?"
}

function row(console: borrow capability Console, width: Int64, marked: Int64) -> ()
effects { console.write<console> } {
    var column = 0
    while column < width decreases { width - column } {
        if column == marked {
            console.write("#")
        } else {
            console.write(digit(column % 3))
        }
        column += 1
    }
    console.write("\n")
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> } {
    var line = 0
    while line < 4 decreases { 4 - line } {
        row(console, 6, line)
        line += 1
    }
    let alias = console
    alias.write("done\n")
}
