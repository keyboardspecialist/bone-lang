module programs.text_unicode_and_escapes

function same(left: Text, right: Text) -> Int64 effects { pure } {
    if left == right { return 1 } else { return 0 }
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return same("café", "café") * 1000 + same("café", "cafe") * 100
        + same("tab\there", "tab\there") * 10 + same("line\n", "line") + a + b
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
