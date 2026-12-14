module programs.legacy_recursive_entry

/// The value main prints.
public function launch(n: Int64) -> Int64 effects { pure } decreases { n } {
    if n == 0 { return 1 } else { return launch(n - 1) + launch(n - 1) }
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, n: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(n)) + "\n")
    return 0
}
