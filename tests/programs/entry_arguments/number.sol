module programs.entry_arguments.number

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

// An Int64 argument is written in decimal, by the rules of `to_int`.
@entry
public function launch(console: capability Console, value: Int64) -> ()
effects { console.write<console> } {
    console.write(to_text(value) + "\n")
}
