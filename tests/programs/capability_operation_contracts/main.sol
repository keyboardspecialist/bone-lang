module programs.capability_operation_contracts

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Meter derives_from sink: capability Console {
    function report(level: Int64) -> Int64 effects { console.write<Self> }
    requires { level >= 0 }
    ensures { result == old(level) * 2 }
    {
        sink.write("level\n")
        if level > 100 { return level }
        return level * 2
    }
}

capability Arguments {
    function count() -> Int64 effects { process.arguments.count<Self> }
    function get(index: Int64) -> Option<Text> effects { process.arguments.get<Self> }
}

capability Scale {
    function limit(scale: Int64) -> Int64 effects { pure }
    requires { scale != 0 }
    ensures { result > 0 }
    {
        return 10 / scale
    }
}

@entry
public function launch(console: capability Console, arguments: capability Arguments,
    scale: capability Scale) -> Int64
effects { console.write<console>, process.arguments.count<arguments> } {
    let meter = Meter { sink = console }
    let count = arguments.count()
    let first = meter.report(3)
    if count == 1 { return meter.report(0 - 1) }
    if count == 2 { return meter.report(500) }
    if count == 3 { return scale.limit(first - 6) }
    if count == 4 { return scale.limit(first - 9) }
    return scale.limit(first - 4)
}
