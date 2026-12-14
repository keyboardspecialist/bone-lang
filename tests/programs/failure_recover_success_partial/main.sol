module programs.failure_recover_success_partial

enum NetworkError {
    timeout,
    refused(status: Int64),
}

enum DiskError {
    full,
    corrupt(block: Int64),
}

function load(source: Int64) -> Int64
effects { fails<NetworkError>, fails<DiskError> }
fails {
    NetworkError.timeout when source == 1
    NetworkError.refused(source * 100) when source >= 4 && source <= 6
    DiskError.full when source == 2
    DiskError.corrupt(source) when source > 100
}
{
    return source * 10
}

// A success arm and arms for NetworkError only: DiskError propagates.
function reachable(source: Int64) -> Bool effects { fails<DiskError> } {
    return try load(source) recover {
        value: Int64 => value > 0
        timeout => false
        refused(status) => status < 500
    }
}

// A success arm next to a typed binding that raises the rest of DiskError again.
function describe(source: Int64) -> Text effects { fails<NetworkError>, fails<DiskError> } {
    return try load(source) recover {
        full => "full"
        other: DiskError => { fail other }
        value: Int64 => "loaded"
    }
}

function bool_code(value: Bool) -> Int64 effects { pure } {
    if value { return 1 }
    return 0
}

function text_code(text: Text) -> Int64 effects { pure } {
    if text == "loaded" { return 10 }
    if text == "full" { return 20 }
    return 30
}

// rule 1: reachable, DiskError recovered by the caller without a success arm
// rule 2: reachable, DiskError recovered by the caller with a success arm
// rule 3: reachable, DiskError unhandled at the entry
// rule 4: describe, everything else unhandled at the entry
// rule 5: describe, NetworkError recovered by the caller, DiskError unhandled
/// The value main prints.
public function launch(rule: Int64, source: Int64) -> Int64
effects { fails<NetworkError>, fails<DiskError> } {
    if rule == 1 {
        let ok = try reachable(source) recover {
            full => false
            corrupt(block) => block > 200
        }
        return bool_code(ok)
    }
    if rule == 2 {
        return try reachable(source) recover {
            ok: Bool => bool_code(ok)
            full => 0 - 1
            corrupt(block) => 0 - block
        }
    }
    if rule == 3 { return bool_code(try reachable(source)) }
    if rule == 4 { return text_code(try describe(source)) }
    return try describe(source) recover {
        text: Text => text_code(text)
        NetworkError => 0 - 9
    }
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, rule: Int64, source: Int64) -> Int64
effects { console.write<console>, fails<NetworkError>, fails<DiskError> } {
    console.write(to_text(try launch(rule, source)) + "\n")
    return 0
}
