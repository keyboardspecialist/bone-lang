module programs.legacy_console_output_before_panic

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

function fail(value: Int64) -> Int64 effects { panic, diverge } {
    panic "helper halted"
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console>, panic, diverge } {
    console.write("before\n")
    let value = fail(1)
    console.write("after\n")
}
