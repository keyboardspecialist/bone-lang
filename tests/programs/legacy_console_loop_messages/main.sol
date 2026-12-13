module programs.legacy_console_loop_messages

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

function advance(current: Int64) -> Int64 effects { pure } {
    return current + 1
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> } {
    var current = 0
    while current < 3 decreases { 3 - current } {
        let message = if current == 1 { "tock\n" } else { "tick\n" }
        console.write(message)
        current = advance(current)
    }
    console.write("done\n")
}
