module programs.failure_handler_loop

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Source {
    function read() -> Int64 effects { source.read<Self> } { return 0 - 1 }
}

capability Base {
    function read() -> Int64 effects { pure } { return 1 }
}

capability Provider {
    function read() -> Int64 effects { pure } { return 7 }
}

enum StepError {
    skip,
    stop,
}

function step(source: borrow capability Source, index: Int64) -> Int64
effects { source.read<source>, fails<StepError> } {
    if index == 2 { fail StepError.skip }
    if index == 5 { fail StepError.stop }
    return source.read() * index
}

function looped(source: borrow capability Source, provider: borrow capability Provider) -> Int64
effects { source.read<source> } {
    var total = 0
    var index = 0
    while index < 8 decreases { 8 - index } {
        index += 1
        total += handle source.read<source> with provider {
            try step(source, index) recover {
                skip => { continue }
                stop => { break }
            }
        }
        total += source.read() * 1000
    }
    return total + source.read() * 100000
}

@entry
public function launch(console: capability Console, source: capability Source,
    base: capability Base, provider: capability Provider) -> Int64
effects { console.write<console> } {
    return handle source.read<source> with base {
        let total = looped(source, provider)
        if source.read() == 1 { console.write("restored\n") }
        if total == 103056 { console.write("total as expected\n") }
        total % 256
    }
}
