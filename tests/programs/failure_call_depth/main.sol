module programs.failure_call_depth

enum DigError {
    bedrock(level: Int64),
}

function dig(level: Int64, remaining: Int64) -> Int64 effects { fails<DigError> } decreases { remaining } {
    if remaining == 0 { fail DigError.bedrock(level) }
    return 1 + try dig(level + 1, remaining - 1)
}

function dig_carefully(level: Int64, remaining: Int64) -> Int64 effects { fails<DigError> } decreases { remaining } {
    if remaining == 0 { fail DigError.bedrock(level) }
    return try dig_carefully(level + 1, remaining - 1) recover {
        bedrock(at) => at * 1000 + level
    }
}

/// The value main prints.
public function launch(mode: Int64, depth: Int64) -> Int64 effects { pure } {
    if mode == 1 {
        return try dig(0, depth) recover { bedrock(level) => 0 - level }
    }
    return try dig_carefully(0, depth) recover { bedrock(level) => 0 - level }
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, mode: Int64, depth: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(mode, depth)) + "\n")
    return 0
}
