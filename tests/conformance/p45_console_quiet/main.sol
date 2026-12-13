module conformance.p45_console_quiet

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

function zero() -> Int64 effects { pure } {
    return 0
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> } {
    let count = zero()
    if count > 0 {
        console.write("unreachable at runtime")
    } else {
        ()
    }
}
