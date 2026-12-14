module programs.for_range_int64_limits

// Ranges at the ends of Int64 do not overflow: the loop stops before the
// high bound, which is never reached by the loop variable.

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

function first_above(limit: Int64) -> Int64 effects { pure } {
    for i in -9223372036854775807 - 1 .. 9223372036854775807 {
        if i > limit { return i }
    }
    return 0
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    for i in 9223372036854775800 .. 9223372036854775807 {
        console.write(to_text(i) + "\n")
    }
    for i in -9223372036854775807 - 1 .. -9223372036854775805 {
        console.write(to_text(i) + "\n")
    }
    var count = 0
    for i in -9223372036854775807 - 1 .. -9223372036854775807 - 1 { count += 1 }
    for i in 9223372036854775807 .. 9223372036854775807 { count += 1 }
    for i in 9223372036854775807 .. -9223372036854775807 - 1 { count += 1 }
    for i in 9223372036854775806 .. 9223372036854775807 { count += 100 }
    console.write("count " + to_text(count) + "\n")
    // The widest range, left early.
    for i in -9223372036854775807 - 1 .. 9223372036854775807 {
        if i == -9223372036854775807 + 1 { break }
        console.write("wide " + to_text(i) + "\n")
    }
    for i in 0 .. 9223372036854775807 {
        if i == 2 { break }
        console.write("long " + to_text(i) + "\n")
    }
    console.write("first above " + to_text(first_above(-9223372036854775807 - 1 + 5)) + "\n")
}
