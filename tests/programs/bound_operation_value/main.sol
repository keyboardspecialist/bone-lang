module programs.bound_operation_value

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Counter {
    function next(value: Int64) -> Int64 effects { pure } { return value + 1 }
}

@entry
public function launch(console: capability Console, counter: capability Counter) -> Int64
effects { console.write<console> } {
    let write = console.write
    write("bound operation\n")
    let next = counter.next
    return next(41)
}
