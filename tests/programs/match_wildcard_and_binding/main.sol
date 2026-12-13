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

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return total(Message.data(a, b)) * 10 + total(Message.stop)
}
