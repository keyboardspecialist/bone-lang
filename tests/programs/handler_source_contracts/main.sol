module programs.handler_source_contracts

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Arguments {
    function count() -> Int64 effects { process.arguments.count<Self> }
    function get(index: Int64) -> Option<Text> effects { process.arguments.get<Self> }
}

capability Source {
    function read(low: Int64) -> Int64 effects { source.read<Self> }
    requires { low >= 0 }
    ensures { result >= old(low) }
    {
        return low
    }
}

capability Provider {
    function read(low: Int64) -> Int64 effects { pure } { return 5 }
}

@entry
public function launch(console: capability Console, arguments: capability Arguments,
    source: capability Source, provider: capability Provider) -> Int64
effects { console.write<console>, process.arguments.count<arguments> } {
    let count = arguments.count()
    return handle source.read<source> with provider {
        console.write("handled\n")
        let fine = source.read(3)
        if count == 1 { source.read(0 - 1) } else { if count == 2 { source.read(9) } else { fine } }
    }
}
