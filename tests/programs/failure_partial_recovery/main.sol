module programs.failure_partial_recovery

enum NetworkError {
    timeout,
    refused(status: Int64),
}

enum DiskError {
    full,
    corrupt(block: Int64),
}

function load(source: Int64) -> Int64
effects { fails<NetworkError>, fails<DiskError>, fails<Text> } {
    if source == 1 { fail NetworkError.timeout }
    if source == 2 { fail NetworkError.refused(503) }
    if source == 3 { fail NetworkError.refused(404) }
    if source == 4 { fail DiskError.full }
    if source == 5 { fail DiskError.corrupt(17) }
    if source == 6 { fail "permission denied" }
    return source * 10
}

function with_retry(source: Int64) -> Int64 effects { fails<DiskError>, fails<Text> } {
    return try load(source) recover {
        timeout => 0 - 1
        refused(status) if status >= 500 => 0 - 2
        refused(status) => 0 - status
    }
}

function from_disk(source: Int64) -> Int64 {
    return try load(source) recover {
        DiskError => 0
    }
}

/// The value main prints.
public function launch(mode: Int64, source: Int64) -> Int64
effects { fails<NetworkError>, fails<DiskError>, fails<Text> } {
    if mode == 1 { return try with_retry(source) }
    if mode == 2 { return try from_disk(source) }
    return try with_retry(source) recover { Text => 0 - 6 }
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, mode: Int64, source: Int64) -> Int64
effects { console.write<console>, fails<NetworkError>, fails<DiskError>, fails<Text> } {
    console.write(to_text(try launch(mode, source)) + "\n")
    return 0
}
