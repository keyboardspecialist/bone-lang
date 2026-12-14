module programs.test_declarations_independent

record Pair {
    left: Int64,
    right: Int64,
}

function descend(remaining: Int64) -> Int64 effects { pure } decreases { remaining } {
    if remaining == 0 { return 0 }
    return 1 + descend(remaining - 1)
}

function churn(count: Int64) -> Int64 effects { pure } {
    var total = 0
    var index = 0
    while index < count decreases { count - index } {
        let pair = Pair { left = index, right = total }
        total = pair.left + pair.right
        index += 1
    }
    return total
}

function positive(value: Int64) -> Int64 effects { pure }
requires { value > 0 }
{
    return value
}

function halt(value: Int64) -> Bool effects { panic } {
    panic "deliberate stop"
}

test "depth exhausted" descend(100000) == 100000

test "depth available again" descend(40) == 40

test "allocation then overflow" churn(5000) + 9223372036854775807 > 0

test "allocation after overflow" churn(5000) == 12497500

test "precondition violated" positive(0) == 0

test "records after precondition" Pair { left = 1, right = 2 } == Pair { left = 1, right = 2 }

test "evaluates to false" churn(10) == 46

test "panic" halt(churn(100))

test "after panic" positive(7) == 7
