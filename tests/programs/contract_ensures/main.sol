module programs.contract_ensures

function clamp(value: Int64, limit: Int64) -> Int64 effects { pure }
ensures {
    result <= limit
    result >= 0
}
{
    if value > limit { return limit } else { return value }
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return clamp(a, b)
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
