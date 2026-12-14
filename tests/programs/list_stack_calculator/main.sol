module programs.list_stack_calculator

// A postfix calculator over the program arguments, with a list as its stack:
// `3 4 + 2 *` prints 14.

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Arguments {
    function count() -> Int64 effects { process.arguments.count<Self> }
    function get(index: Int64) -> Option<Text> effects { process.arguments.get<Self> }
}

enum CalcError {
    missing_operand(token: Text),
    unknown(token: Text),
    leftover(count: Int64),
    empty,
}

function pop(stack: inout List<Int64>, token: Text) -> Int64 effects { fails<CalcError> }
ensures { length(stack) == length(old(stack)) - 1 }
{
    if length(stack) == 0 { fail CalcError.missing_operand(token) }
    let top = stack[length(stack) - 1]
    var rest: List<Int64> = []
    for i in 0 .. length(stack) - 1 { rest += [stack[i]] }
    stack = rest
    return top
}

function evaluate(tokens: List<Text>) -> Int64 effects { fails<CalcError> } {
    var stack: List<Int64> = []
    for token in tokens {
        if token == "+" || token == "-" || token == "*" || token == "max" {
            let right = try pop(stack, token)
            let left = try pop(stack, token)
            var value = 0
            if token == "+" { value = left + right }
            if token == "-" { value = left - right }
            if token == "*" { value = left * right }
            if token == "max" { value = if left > right { left } else { right } }
            stack += [value]
            continue
        }
        if token == "dup" {
            let top = try pop(stack, token)
            stack += [top, top]
            continue
        }
        match to_int(token) {
            some(number) => { stack += [number] }
            none => { fail CalcError.unknown(token) }
        }
    }
    if length(stack) == 0 { fail CalcError.empty }
    if length(stack) > 1 { fail CalcError.leftover(length(stack)) }
    return stack[0]
}

@entry
public function launch(console: capability Console, arguments: capability Arguments) -> Int64
effects { console.write<console> process.arguments.count<arguments> process.arguments.get<arguments> }
{
    var tokens: List<Text> = []
    for i in 0 .. arguments.count() {
        match arguments.get(i) {
            some(token) => { tokens += [token] }
            none => { break }
        }
    }
    let result = try evaluate(tokens) recover {
        missing_operand(token) => {
            console.write("not enough operands for " + token + "\n")
            return 1
        }
        unknown(token) => {
            console.write("unknown token " + token + "\n")
            return 1
        }
        leftover(count) => {
            console.write(to_text(count) + " values left\n")
            return 1
        }
        empty => {
            console.write("nothing to compute\n")
            return 1
        }
    }
    console.write(to_text(result) + "\n")
    return 0
}
