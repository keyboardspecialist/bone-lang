module programs.control_if_value

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let larger = if a > b { a } else { b }
    let sign = if larger > 0 { 1 } else { if larger == 0 { 0 } else { 0 - 1 } }
    return larger * 10 + sign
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
