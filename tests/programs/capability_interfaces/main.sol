module programs.capability_interfaces

enum ProbeError {
    too_high(value: Int64),
}

/// An interface: no operation has a body.
capability Clock {
    function now() -> Int64 effects { clock.now<Self> }
    ensures { result >= 0 }
}

/// Declares fewer effects than Clock: none.
capability FixedClock: Clock {
    function now() -> Int64 effects { pure } { return 1700 }
}

/// Breaks the interface's ensures, which binds every implementation.
capability BrokenClock: Clock {
    function now() -> Int64 effects { pure } { return 0 - 1 }
}

capability Sensor {
    function read(channel: Int64) -> Int64 effects { sensor.read<Self>, fails<ProbeError> }
    requires { channel >= 0 }
}

/// Names its parameter differently; parameters bind by position.
capability FixedSensor: Sensor {
    function read(input: Int64) -> Int64 effects { fails<ProbeError> }
    ensures { result == 7 }
    {
        if input > 5 { fail ProbeError.too_high(input) }
        return 7
    }
}

/// A Sol implementation of the host's Console.
capability QuietConsole: Console {
    function write(value: Text) -> () effects { pure } { return () }
}

/// A wrapper: implements Console over a source Console. Its writes count as
/// writes to the source.
capability ShoutingConsole: Console from sink: capability Console {
    function write(value: Text) -> () effects { console.write<Self> } {
        sink.write("! ")
        sink.write(value)
    }
}

function elapsed(clock: borrow capability Clock, start: Int64) -> Int64
effects { clock.now<clock> } {
    return clock.now() - start
}

function chatter(console: borrow capability Console) -> () effects { console.write<console> } {
    console.write("loud\n")
}

function probe(sensor: borrow capability Sensor, channel: Int64) -> Int64
effects { sensor.read<sensor>, fails<ProbeError> } {
    return try sensor.read(channel)
}

@entry
public function launch(console: capability Console, arguments: List<Text>) -> Int64
effects { console.write<console>, fails<ProbeError> } {
    let scenario = length(arguments)
    let clock = FixedClock {}
    if elapsed(clock, 1000) == 700 { console.write("fixed clock\n") }
    if scenario == 1 {
        let broken = BrokenClock {}
        return elapsed(broken, 0)
    }
    let sensor = FixedSensor {}
    let value = try probe(sensor, 2) recover {
        too_high(value) => 0 - value
    }
    if value == 7 { console.write("sensor\n") }
    if scenario == 2 { return try probe(sensor, 0 - 1) }
    if scenario == 3 { return try probe(sensor, 9) }
    let recovered = try probe(sensor, 8) recover {
        too_high(value) => value
    }
    if recovered == 8 { console.write("failure recovered\n") }
    let quiet = QuietConsole {}
    chatter(quiet)
    chatter(console)
    let shouting = ShoutingConsole { sink = console }
    chatter(shouting)
    return value
}
