module programs.control_block_value_trailing_statement

function g(a: Int64) -> Int64 effects { pure } {
    return a + 1
}

function ends_in_let(a: Int64) -> () effects { pure } {
    g(a)
    let y = 1
}

function ends_in_var(a: Int64) -> () effects { pure } {
    g(a)
    var y = a
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    ends_in_let(a)
    ends_in_var(b)
    var count = 0
    let after_let = {
        g(a)
        let y = 2
    }
    let after_var = {
        g(b)
        var z = 3
    }
    let after_assignment = {
        g(a)
        count = g(a)
    }
    let after_loop = {
        g(a)
        while count < b decreases { b - count } {
            count += 1
        }
    }
    let nested = {
        g(a)
        {
            g(b)
            let w = 4
        }
    }
    let inner_value = {
        let outer = 5
        {
            let x = g(a)
            x * 10
        }
    }
    if after_let == () && after_var == () && after_assignment == () && after_loop == ()
    && nested == () {
        return inner_value + count
    } else {
        return 0
    }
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
