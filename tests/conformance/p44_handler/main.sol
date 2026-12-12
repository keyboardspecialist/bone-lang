module conformance.p44_handler

capability Source {
    function read() -> Int64 effects { source.read<Self> } { return 1 }
}

capability Provider {
    function read() -> Int64 effects { pure } { return 2 }
}

@entry
public function launch(left: capability Source, right: capability Source,
    provider: capability Provider) -> Int64
effects { source.read<left>, source.read<right>, panic } {
    let l = left
    let r = right
    let p = provider
    let inside = handle source.read<l> with p {
        l.read() * 100 + r.read() * 10 + l.read()
    }
    return inside * 10 + l.read()
}
