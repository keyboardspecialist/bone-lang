module programs.recursion_measure

// Self recursion with a measure that holds.
function sum_to(n: Int64) -> Int64 effects { pure }
requires { n >= 0 }
decreases { n }
{
    if n == 0 { return 0 }
    return n + sum_to(n - 1)
}

// Mutual recursion: both functions on the cycle state a measure.
function even(n: Int64) -> Bool effects { pure } decreases { n } {
    if n <= 0 { return true }
    return odd(n - 1)
}

function odd(n: Int64) -> Bool effects { pure } decreases { n } {
    if n <= 0 { return false }
    return even(n - 1)
}

// Recursion through a function value is checked the same way.
function down(n: Int64) -> Int64 effects { pure } decreases { n } {
    if n <= 0 { return 0 }
    let next = down
    return 1 + next(n - 1)
}

// The last call may begin with a negative measure: it recurses no further.
function steps(n: Int64) -> Int64 effects { pure } decreases { n } {
    if n < 0 { return 0 }
    return 1 + steps(n - 2)
}

// A call from a negative measure stops the program.
function sink(n: Int64) -> Int64 effects { pure } decreases { n } {
    if n <= -3 { return 0 }
    return sink(n - 1)
}

// A measure that does not get smaller stops the program.
function stall(n: Int64) -> Int64 effects { pure } decreases { n } {
    if n == 0 { return 0 }
    return stall(n)
}

// The same through a function value.
function stall_value(n: Int64) -> Int64 effects { pure } decreases { n } {
    if n == 0 { return 0 }
    let again = stall_value
    return again(n)
}

// A tree walk needs no measure: each call takes a part of its parameter.
enum Tree {
    leaf,
    node(value: Int64, left: Tree, right: Tree),
}

function grow(depth: Int64) -> Tree effects { pure } decreases { depth } {
    if depth <= 0 { return Tree.leaf }
    return Tree.node(depth, grow(depth - 1), grow(depth - 1))
}

function total(tree: Tree) -> Int64 effects { pure } {
    return match tree {
        leaf => 0
        node(value, left, right) => value + total(left) + total(right)
    }
}

/// The value main prints.
public function launch(mode: Int64, n: Int64) -> Int64 effects { pure } {
    if mode == 1 { return sum_to(n) }
    if mode == 2 {
        if even(n) { return 1 }
        return 0
    }
    if mode == 3 { return down(n) }
    if mode == 4 { return steps(n) }
    if mode == 5 { return sink(n) }
    if mode == 6 { return stall(n) }
    if mode == 7 { return stall_value(n) }
    return total(grow(n))
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, mode: Int64, n: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(mode, n)) + "\n")
    return 0
}
