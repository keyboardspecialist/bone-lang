module programs.handler_nesting

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Source {
    function read() -> Int64 effects { source.read<Self> } { return 1000 }
}

capability Base {
    function read() -> Int64 effects { pure } { return 1 }
}

capability Inner {
    function read() -> Int64 effects { pure } { return 20 }
}

capability Outer {
    function read() -> Int64 effects { pure } { return 300 }
}

@entry
public function launch(console: capability Console, left: capability Source,
    right: capability Source, base: capability Base, inner: capability Inner,
    outer: capability Outer) -> ()
effects { console.write<console> } {
    handle source.read<left> with base {
        handle source.read<right> with base {
            let innermost = handle source.read<left> with outer {
                handle source.read<left> with inner {
                    left.read()
                }
            }
            let separate = handle source.read<left> with inner {
                handle source.read<right> with outer {
                    left.read() + right.read()
                }
            }
            let restored = handle source.read<left> with outer {
                let nested = handle source.read<left> with inner {
                    left.read()
                }
                nested + left.read()
            }
            if innermost == 20 { console.write("innermost handler wins\n") }
            if separate == 320 { console.write("roots are matched separately\n") }
            if restored == 320 { console.write("outer handler restored\n") }
            if left.read() + right.read() == 2 { console.write("base handlers restored\n") }
        }
    }
}
