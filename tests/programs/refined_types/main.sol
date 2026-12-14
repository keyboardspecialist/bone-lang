module programs.refined_types

type Percent = refined Int64 where self >= 0 && self <= 100

function within(value: Int64) -> Bool effects { pure } {
    return value % 2 == 0
}

type EvenPercent = refined Int64 where within(self) && self <= 100

function make(value: Int64) -> Percent effects { pure } {
    return Percent(value)
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let first = make(a)
    let second = EvenPercent(b)
    if first == Percent(a) { return 1 }
    return 0
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, a: Int64, b: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(a, b)) + "\n")
    return 0
}
