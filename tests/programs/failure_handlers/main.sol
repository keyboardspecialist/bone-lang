module programs.failure_handlers

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Arguments {
    function count() -> Int64 effects { process.arguments.count<Self> }
    function get(index: Int64) -> Option<Text> effects { process.arguments.get<Self> }
}

enum ProbeError {
    too_high(value: Int64),
    disabled,
}

capability Sensor {
    function read(channel: Int64) -> Int64 effects { sensor.read<Self> } {
        return 0 - 1
    }
}

capability Calibrated {
    function read(channel: Int64) -> Int64 effects { pure } {
        return 1000 + channel
    }
}

capability Fixed {
    function read(channel: Int64) -> Int64 effects { pure } {
        return 7
    }
}

function probe(sensor: borrow capability Sensor, channel: Int64, limit: Int64) -> Int64
effects { sensor.read<sensor>, fails<ProbeError> } {
    let value = sensor.read(channel)
    if value > limit { fail ProbeError.too_high(value) }
    return value
}

function sample(sensor: borrow capability Sensor, fixed: borrow capability Fixed,
    channel: Int64, limit: Int64) -> Int64
effects { sensor.read<sensor>, fails<ProbeError> } {
    let handled = handle sensor.read<sensor> with fixed {
        if limit == 0 { fail ProbeError.disabled }
        try probe(sensor, channel, limit)
    }
    return handled * 10000 + sensor.read(channel)
}

function report(console: borrow capability Console, sensor: borrow capability Sensor,
    fixed: borrow capability Fixed, channel: Int64, limit: Int64) -> Int64
effects { console.write<console>, sensor.read<sensor> } {
    let value = try sample(sensor, fixed, channel, limit) recover {
        too_high(value) => {
            console.write("too high\n")
            0 - value
        }
        disabled => {
            console.write("disabled\n")
            0
        }
    }
    if sensor.read(channel) == 1000 + channel { console.write("sensor reached again\n") }
    return value
}

@entry
public function launch(console: capability Console, arguments: capability Arguments,
    sensor: capability Sensor, calibrated: capability Calibrated, fixed: capability Fixed) -> Int64
effects { console.write<console>, process.arguments.count<arguments>, fails<ProbeError> } {
    let scenario = arguments.count()
    return handle sensor.read<sensor> with calibrated {
        if sensor.read(2) == 1002 { console.write("sensor before\n") }
        if scenario == 0 {
            let value = report(console, sensor, fixed, 2, 100)
            return value / 10000 * 10 + value % 10000 - 1000
        }
        if scenario == 1 { return report(console, sensor, fixed, 2, 5) + 50 }
        if scenario == 2 { return report(console, sensor, fixed, 2, 0) }
        console.write("unhandled\n")
        try sample(sensor, fixed, 2, 5)
    }
}
