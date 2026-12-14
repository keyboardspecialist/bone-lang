module programs.text_from_int.digits

// The number of characters in the decimal form of value.
/// The value main prints.
public function launch(value: Int64) -> Int64 effects { pure } {
    return length(to_text(value))
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, value: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(value)) + "\n")
    return 0
}
