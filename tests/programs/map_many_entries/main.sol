module programs.map_many_entries

// Builds a map with n entries, changes every entry, removes every third key
// and checks the result against a list kept alongside.
function checksum(n: Int64) -> Int64
effects { pure }
requires { n >= 0 }
{
    var squares: Map<Int64, Int64> = [:]
    var expected: List<Int64> = []
    for i in 0 .. n {
        squares[i * 7919 % 10007] = i * i
        expected += [i * i]
    }
    var snapshot = squares
    for i in 0 .. n {
        squares[i * 7919 % 10007] += 1
    }
    for i in 0 .. n {
        if i % 3 == 0 { squares = remove(squares, i * 7919 % 10007) }
    }
    if !(all i in 0 .. n { snapshot[i * 7919 % 10007] == expected[i] }) { return -1 }
    if !(all i in 0 .. n { i % 3 == 0 || squares[i * 7919 % 10007] == expected[i] + 1 }) { return -2 }
    var position = 0
    for (key, value) in squares {
        while position % 3 == 0 decreases { 3 - position % 3 } { position += 1 }
        if key != position * 7919 % 10007 { return -3 }
        position += 1
    }
    return length(squares) * 1000000 + length(snapshot) + (sum (_, v) in squares { v % 1000 })
}

/// The value main prints.
public function launch(n: Int64) -> Int64 effects { pure } {
    return checksum(n) % 1000000007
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
