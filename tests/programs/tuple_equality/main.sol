module programs.tuple_equality


/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let left = (a, b > 0, "x")
    let right = (b, a > 0, "x")
    var result = 0
    if left == right { result += 1 }
    if left != (a, b > 0, "y") { result += 10 }
    if (left, 1) == (left, 1) { result += 100 }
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
