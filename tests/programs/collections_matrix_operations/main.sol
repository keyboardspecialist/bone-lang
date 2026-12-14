module programs.collections_matrix_operations

function rectangular(m: List<List<Int64>>) -> Bool effects { pure } {
    return length(m) > 0 && all row in m { length(row) == length(m[0]) && length(row) > 0 }
}

function transposed(m: List<List<Int64>>) -> List<List<Int64>>
effects { pure }
requires { rectangular(m) }
ensures {
    length(result) == length(m[0])
    all r in 0 .. length(m) { all c in 0 .. length(m[0]) { result[c][r] == m[r][c] } }
}
{
    var out: List<List<Int64>> = []
    for c in 0 .. length(m[0]) {
        var row: List<Int64> = []
        for r in 0 .. length(m) { row += [m[r][c]] }
        out += [row]
    }
    return out
}

function product(a: List<List<Int64>>, b: List<List<Int64>>) -> List<List<Int64>>
effects { pure }
requires {
    rectangular(a)
    rectangular(b)
    length(a[0]) == length(b)
}
ensures {
    length(result) == length(a)
    all row in result { length(row) == length(b[0]) }
    all i in 0 .. length(a) { all j in 0 .. length(b[0]) { result[i][j] == sum k in 0 .. length(b) { a[i][k] * b[k][j] } } }
}
{
    let columns = transposed(b)
    var out: List<List<Int64>> = []
    for row in a {
        var line: List<Int64> = []
        for column in columns {
            var total = 0
            for k in 0 .. length(row) { total += row[k] * column[k] }
            line += [total]
        }
        out += [line]
    }
    return out
}

// The identity matrix of size n, filled in place.
function identity(n: Int64) -> List<List<Int64>>
effects { pure }
requires { n > 0 }
ensures { all i in 0 .. n { all j in 0 .. n { (result[i][j] == 1) == (i == j) } } }
{
    var row: List<Int64> = []
    for _ in 0 .. n { row += [0] }
    var out: List<List<Int64>> = []
    for _ in 0 .. n { out += [row] }
    for i in 0 .. n { out[i][i] = 1 }
    return out
}

function checksum(m: List<List<Int64>>) -> Int64 effects { pure } {
    var total = 0
    var weight = 1
    for row in m {
        for x in row {
            total += x * weight
            weight += 1
        }
    }
    return total
}

/// The value main prints.
public function launch(scenario: Int64, n: Int64) -> Int64 effects { pure } {
    let a = [[1, 2, 3], [4, 5, 6]]
    let b = [[7, 8], [9, 10], [11, n]]
    if scenario == 0 { return checksum(transposed(a)) }
    if scenario == 1 { return checksum(product(a, b)) }
    if scenario == 2 { return checksum(product(identity(n), identity(n))) }
    if scenario == 3 { return checksum(product(a, identity(3))) - checksum(a) }
    if scenario == 4 { return checksum(product(a, a)) }
    return checksum(transposed([[1, 2], [n]]))
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, scenario: Int64, n: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(scenario, n)) + "\n")
    return 0
}
