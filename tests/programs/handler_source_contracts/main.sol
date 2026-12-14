module programs.handler_source_contracts

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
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
public function launch(console: capability Console, arguments: List<Text>,
    source: capability Source, provider: capability Provider) -> Int64
effects { console.write<console> } {
    let count = length(arguments)
    return handle source.read<source> with provider {
        console.write("handled\n")
        let fine = source.read(3)
        if count == 1 { source.read(0 - 1) } else { if count == 2 { source.read(9) } else { fine } }
    }
}
