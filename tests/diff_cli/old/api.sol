module diffs.api

capability Console {
    function write(value: Text) -> ()
    effects { console.write<Self> }
}

public capability Store {
    function put(value: Int64) -> ()
    effects { store.put<Self> }

    function size() -> Int64
    effects { store.size<Self> }
}

capability Clock {
    function now() -> Int64
    effects { clock.now<Self> }
}

public function parameters(a: Int64) -> Int64 effects { pure } {
    return a
}

public function access_mode(text: Text) -> Int64 effects { pure } {
    return 1
}

public function result_type(a: Int64) -> Int64 effects { pure } {
    return a
}

public function generic<T>(item: T) -> Int64 effects { pure } {
    return 1
}

public function effects_change(console: capability Console) -> () effects { pure } {
    return ()
}

public function authority(a: Int64) -> Int64 effects { pure } {
    return a
}

public function stronger(a: Int64) -> Int64
effects { pure }
requires { a > 0 }
ensures { result >= 0 }
{
    return a
}

public function weaker(a: Int64) -> Int64
effects { pure }
ensures { result >= 0 }
{
    if a < 0 {
        return 0
    } else {
        return a
    }
}

public function reworded(a: Int64) -> Int64
effects { pure }
requires { a > 0 }
ensures { result >= 0 }
{
    return a
}

/// Doubles a value.
public function body_only(a: Int64) -> Int64 effects { pure } {
    return a + a
}

/// Sums a few steps.
public function long_body(a: Int64) -> Int64 effects { pure } {
    var total = a
    total += 1
    total += 2
    total += 3
    total += 4
    total += 5
    total += 6
    total += 7
    total += 8
    total += 9
    return total
}

/// Halves a value.
public function documented(a: Int64) -> Int64 effects { pure } {
    return a / 2
}

@stable("diffs.renamed.v1")
public function old_name(a: Int64) -> Int64 effects { pure } {
    return a
}

function was_private() -> Int64 effects { pure } {
    return 1
}

public function removed_function() -> Int64 effects { pure } {
    return 2
}

@entry
public function launch(console: capability Console) -> Int64
effects { console.write<console> }
{
    console.write("hi")
    return 0
}

test "unchanged test" 1 + 1 == 2

test "edited test" parameters(2) == 2

test "removed test" parameters(3) == 3
