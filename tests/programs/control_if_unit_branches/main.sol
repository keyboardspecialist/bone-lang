module programs.control_if_unit_branches

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var count = 0
    if a > 0 { count += 1 } else { () }
    if b > 0 { () } else { count += 10 }
    return count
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
