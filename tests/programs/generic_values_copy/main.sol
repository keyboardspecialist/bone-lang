module programs.generic_values_copy

record Box<T> {
    value: T,
}

enum Maybe<T> {
    just(value: T),
    nothing,
}

function total(box: Box<Int64>, maybe: Maybe<Box<Int64>>) -> Int64 effects { pure } {
    return box.value + match maybe {
        just(inner) => inner.value
        nothing => 0
    }
}

function bump(box: inout Box<Int64>) -> () effects { pure } {
    box.value += 1
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let box = Box { value = a }
    let wrapped = Maybe.just(box)
    let option = Option.some(box)
    var changed = box
    bump(changed)
    changed.value += b
    let first = total(box, wrapped)
    let second = total(box, wrapped)
    let third = match option {
        some(inner) => inner.value
        none => 0
    }
    let fourth = match option {
        some(inner) => inner.value
        none => 0
    }
    if option == Option.some(box) && wrapped != Maybe.nothing {
        return first + second + third + fourth + changed.value * 1000
    }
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
