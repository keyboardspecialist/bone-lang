module programs.memory_growth

record Sample {
    index: Int64,
    payload: (Int64, Int64, Int64),
}

function checksum(count: Int64) -> Int64 effects { pure } {
    var index = 0
    var total = 0
    while index < count decreases { count - index } {
        let sample = Sample { index = index, payload = (index, index + 1, index + 2) }
        total = (total + sample.payload.2 - sample.index) % 1000003
        index += 1
    }
    return total
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return checksum(a) + b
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
