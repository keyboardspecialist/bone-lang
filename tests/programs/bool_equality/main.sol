module programs.bool_equality

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let left = a > 0
    let right = b > 0
    var result = 0
    if left == right { result += 1 } else { () }
    if left != right { result += 10 } else { () }
    if left == true { result += 100 } else { () }
    if (a == b) == (b == a) { result += 1000 } else { () }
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
