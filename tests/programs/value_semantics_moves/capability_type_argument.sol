module programs.value_semantics_moves.capability_type_argument

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

record Box<T> {
    value: T,
}

record Holder {
    console: capability Console,
}

function identity<T>(value: T) -> T effects { pure } {
    return value
}

function double(value: Int64) -> Int64 effects { pure } {
    return value * 2
}

function boxed(console: capability Console) -> () effects { pure } {
    let box = Box { value = console }
}

function passed(console: capability Console) -> () effects { pure } {
    let same = identity(console)
}

function held(holder: Holder) -> () effects { pure } {
    let kept = Option.some(holder)
}

function callback() -> () effects { pure } {
    let same = identity(double)
}

function declared(box: Box<capability Console>) -> () effects { pure } {
}
