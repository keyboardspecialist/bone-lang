module programs.match_wildcard_and_binding

enum Message {
    data(first: Int64, second: Int64),
    stop,
}

function total(message: Message) -> Int64 effects { pure } {
    return match message {
        data(first, _) if first < 0 => 0 - 1
        data(_, second) => second
        _ => 0
    }
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return total(Message.data(a, b)) * 10 + total(Message.stop)
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, a: Int64, b: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(a, b)) + "\n")
    return 0
}
