module programs.bool_values_as_data

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let both = a > 0 && b > 0
    let either = a > 0 || b > 0
    let neither = !either
    var result = 0
    if both { result += 1 } else { () }
    if either { result += 10 } else { () }
    if neither { result += 100 } else { () }
    return result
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
