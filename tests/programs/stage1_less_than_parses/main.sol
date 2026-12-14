module programs.stage1_less_than_parses

// `<` followed by a call, a type name or a member access is a comparison,
// not the start of type arguments.

type Limit = distinct Int64

function double(x: Int64) -> Int64 effects { pure } { return x * 2 }

function both(first: Bool, second: Bool) -> Int64 effects { pure } {
    if first && second { return 1 }
    if first { return 2 }
    if second { return 3 }
    return 4
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var result = 0
    if a < double(b) { result += 1 }
    let name = "5"
    if name < to_text(a) { result += 10 }
    result += both(a < b, true) * 100
    result += both(a < b, a > b) * 1000
    if a < Limit(2).value { result += 10000 }
    if a < double(b) && b < Limit(a).value { result += 100000 }
    let xs = [a, b]
    if xs[0] < xs[1] { result += 1000000 }
    return result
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
