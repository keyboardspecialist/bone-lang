module programs.limit_steps

/// The value main prints.
public function launch(count: Int64) -> Int64 effects { pure } {
    var index = 0
    while index < count decreases { count - index } {
        index += 1
    }
    return index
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
