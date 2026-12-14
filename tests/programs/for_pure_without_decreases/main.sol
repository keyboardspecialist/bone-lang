module programs.for_pure_without_decreases

// A function whose only loops are for loops terminates by construction: it
// needs no decreases and may declare effects { pure }.

function is_prime(n: Int64) -> Bool effects { pure } {
    if n < 2 { return false }
    for d in 2 .. n {
        if d * d > n { break }
        if n % d == 0 { return false }
    }
    return true
}

function primes_below(limit: Int64) -> List<Int64> effects { pure }
ensures { all p in result { p < limit } }
{
    var found: List<Int64> = []
    for n in 0 .. limit {
        if is_prime(n) { found += [n] }
    }
    return found
}

// Counts pairs of primes below limit that differ by two.
function twin_pairs(limit: Int64) -> Int64 effects { pure } {
    let primes = primes_below(limit)
    var pairs = 0
    for i in 1 .. length(primes) {
        for j in 0 .. i {
            if primes[i] - primes[j] == 2 { pairs += 1 }
        }
    }
    return pairs
}

/// The value main prints.
public function launch(limit: Int64) -> Int64 effects { pure } {
    return length(primes_below(limit)) * 1000 + twin_pairs(limit)
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, limit: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(limit)) + "\n")
    return 0
}
