module programs.loop_clauses

// The loop of the specification: both clauses hold.
function sum_to(limit: Int64) -> Int64 effects { pure }
requires { limit >= 0 }
ensures { result >= 0 }
{
    var index = 0
    var total = 0
    while index < limit
    invariant { index >= 0 && total >= 0 }
    decreases { limit - index } {
        index += 1
        total += index
    }
    return total
}

// The invariant is checked on entry, before the condition.
function from(start: Int64, limit: Int64) -> Int64 effects { pure } {
    var index = start
    while index < limit
    invariant { index >= 0 }
    decreases { limit - index } {
        index += 1
    }
    return index
}

// The invariant stops holding after an iteration.
function capped(limit: Int64, cap: Int64) -> Int64 effects { pure } {
    var index = 0
    var total = 0
    while index < limit
    invariant { total <= cap }
    decreases { limit - index } {
        index += 1
        total += index
    }
    return total
}

// A step of zero leaves the measure where it was.
function stepping(limit: Int64, step: Int64) -> Int64 effects { pure } {
    var index = 0
    while index < limit
    decreases { limit - index } {
        index += step
    }
    return index
}

// The measure goes below zero and the body runs again.
function short_measure(limit: Int64) -> Int64 effects { pure } {
    var index = 0
    while index < limit
    decreases { 3 - index } {
        index += 1
    }
    return index
}

// A last run that breaks may begin with a negative measure.
function overshoot(limit: Int64, step: Int64) -> Int64 effects { pure } {
    var index = 0
    loop decreases { limit - index } {
        if index >= limit { break } else { () }
        index += step
    }
    return index
}

/// The value main prints.
public function launch(case_number: Int64, argument: Int64) -> Int64 effects { pure } {
    if case_number == 1 { return sum_to(argument) } else { () }
    if case_number == 2 { return from(argument, 5) } else { () }
    if case_number == 3 { return capped(argument, 10) } else { () }
    if case_number == 4 { return stepping(5, argument) } else { () }
    if case_number == 5 { return short_measure(argument) } else { () }
    return overshoot(10, argument)
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, case_number: Int64, argument: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(case_number, argument)) + "\n")
    return 0
}
