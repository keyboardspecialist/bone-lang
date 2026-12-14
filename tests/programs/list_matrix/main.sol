module programs.list_matrix

// Square matrices as lists of rows: build, transpose, multiply, and compare
// A * B transposed with B transposed * A transposed.

function matrix(n: Int64, seed: Int64) -> List<List<Int64>> effects { pure }
ensures { length(result) == n }
{
    var rows: List<List<Int64>> = []
    for r in 0 .. n {
        var row: List<Int64> = []
        for c in 0 .. n { row += [(r * 7 + c * 3 + seed) % 11 - 5] }
        rows += [row]
    }
    return rows
}

function transpose(m: List<List<Int64>>) -> List<List<Int64>> effects { pure } {
    var out = m
    for r in 0 .. length(m) {
        for c in 0 .. length(m) { out[c][r] = m[r][c] }
    }
    return out
}

function multiply(a: List<List<Int64>>, b: List<List<Int64>>) -> List<List<Int64>> effects { pure }
requires { length(a) == length(b) }
{
    let n = length(a)
    var out = a
    for r in 0 .. n {
        for c in 0 .. n {
            var cell = 0
            for k in 0 .. n { cell += a[r][k] * b[k][c] }
            out[r][c] = cell
        }
    }
    return out
}

function trace(m: List<List<Int64>>) -> Int64 effects { pure } {
    var sum = 0
    for i in 0 .. length(m) { sum += m[i][i] }
    return sum
}

/// The value main prints.
public function launch(n: Int64, seed: Int64) -> Int64 effects { pure } {
    let a = matrix(n, seed)
    let b = matrix(n, seed + 1)
    let product = multiply(a, b)
    let left = transpose(product)
    let right = multiply(transpose(b), transpose(a))
    if left != right { return -1 }
    // transpose and multiply built from copies: the inputs are unchanged.
    if a != matrix(n, seed) || b != matrix(n, seed + 1) { return -2 }
    return trace(product)
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, n: Int64, seed: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(n, seed)) + "\n")
    return 0
}
