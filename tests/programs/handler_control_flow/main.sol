module programs.handler_control_flow

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Source {
    function read() -> Int64 effects { source.read<Self> } { return 1000 }
}

capability Base {
    function read() -> Int64 effects { pure } { return 1 }
}

capability Provider {
    function read() -> Int64 effects { pure } { return 7 }
}

function early(source: borrow capability Source, provider: borrow capability Provider,
    leave: Bool) -> Int64
effects { source.read<source> } {
    let value = handle source.read<source> with provider {
        if leave { return source.read() * 100 }
        source.read()
    }
    return value + source.read()
}

function maybe(source: borrow capability Source, provider: borrow capability Provider,
    present: Bool) -> Option<Int64>
effects { source.read<source> } {
    let found = handle source.read<source> with provider {
        let wrapped = if present { Option.some(source.read()) } else { Option.none }
        match wrapped {
            some(inner) => inner
            none => { return Option.none }
        }
    }
    return Option.some(found + source.read())
}

function looped(source: borrow capability Source, provider: borrow capability Provider)
-> Int64
effects { source.read<source> } {
    var total = 0
    var index = 0
    while index < 6 decreases { 6 - index } {
        index += 1
        handle source.read<source> with provider {
            if index == 2 { continue }
            if index == 5 { break }
            total += source.read()
        }
        total += source.read() * 100
    }
    return total + source.read() * 10000
}

@entry
public function launch(console: capability Console, source: capability Source,
    base: capability Base, provider: capability Provider) -> ()
effects { console.write<console> } {
    handle source.read<source> with base {
        if early(source, provider, true) == 700 { console.write("return leaves the handler\n") }
        if early(source, provider, false) == 8 { console.write("handler ends with its body\n") }
        if source.read() == 1 { console.write("restored after return\n") }
        if maybe(source, provider, true) == Option.some(8) { console.write("propagation success\n") }
        if maybe(source, provider, false) == Option.none {
            console.write("propagation leaves the handler\n")
        }
        if source.read() == 1 { console.write("restored after propagation\n") }
        if looped(source, provider) == 10321 {
            console.write("break and continue leave the handler\n")
        }
    }
}
