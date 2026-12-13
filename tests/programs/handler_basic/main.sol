module programs.handler_basic

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Source {
    function read() -> Int64 effects { source.read<Self> } { return 1000 }
    function scale(value: Int64) -> Int64 effects { source.scale<Self> } { return value * 1000 }
}

capability Base {
    function read() -> Int64 effects { pure } { return 1 }
    function scale(value: Int64) -> Int64 effects { pure } { return value * 2 }
}

capability Provider {
    function read() -> Int64 effects { pure } { return 2 }
    function scale(value: Int64) -> Int64 effects { pure } { return value * 10 }
}

function total(source: borrow capability Source) -> Int64
effects { source.read<source>, source.scale<source> } {
    return source.scale(source.read())
}

function check(console: borrow capability Console, left: borrow capability Source,
    right: borrow capability Source, provider: borrow capability Provider) -> ()
effects {
    console.write<console>, source.read<left>, source.read<right>,
    source.scale<left>, source.scale<right>
} {
    if total(left) == 2 { console.write("base providers\n") }
    let read_handled = handle source.read<left> with provider {
        total(left) * 100 + total(right)
    }
    if read_handled == 402 { console.write("handled by root in callees\n") }
    let both_handled = handle source.read<left> with provider {
        handle source.scale<left> with provider {
            total(left)
        }
    }
    if both_handled == 20 { console.write("two operations handled\n") }
    if total(left) == 2 { console.write("restored\n") }
}

@entry
public function launch(console: capability Console, left: capability Source,
    right: capability Source, base: capability Base, provider: capability Provider) -> ()
effects { console.write<console> } {
    handle source.read<left> with base {
        handle source.read<right> with base {
            handle source.scale<left> with base {
                handle source.scale<right> with base {
                    check(console, left, right, provider)
                }
            }
        }
    }
}
