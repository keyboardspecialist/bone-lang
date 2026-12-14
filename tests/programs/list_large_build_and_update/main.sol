module programs.list_large_build_and_update

/// Builds and updates lists far too large to copy once per step: every loop
/// here does a constant amount of work per element only while appending to a
/// `var` list and assigning one of its elements happen where the list is.

record Cell {
    visits: Int64,
    label: Text,
}

record Board {
    name: Text,
    rows: List<List<Int64>>,
    log: List<Int64>,
}

function checksum(values: List<Int64>) -> Int64
effects { pure }
{
    var total = 0
    for value in values {
        total = (total * 31 + value) % 1000003
    }
    return total
}

/// Appends and then rewrites every element of a flat list.
function flat(count: Int64) -> Int64
effects { pure }
{
    var values: List<Int64> = []
    for index in 0 .. count {
        values += [index]
    }
    for index in 0 .. length(values) {
        values[index] = values[index] * 2 + 1
    }
    for index in 0 .. length(values) {
        values[index] += index % 3
    }
    return checksum(values)
}

/// Updates one field of every record in a list.
function records(count: Int64) -> Int64
effects { pure }
{
    var cells: List<Cell> = []
    for index in 0 .. count {
        cells += [Cell { visits = index % 5, label = "c" }]
    }
    for index in 0 .. length(cells) {
        cells[index].visits += 1
    }
    return sum cell in cells { cell.visits } % 1000003
}

/// Appends to and updates lists held in a record, two levels down.
function nested(side: Int64) -> Int64
effects { pure }
{
    var board = Board { name = "board", rows = [], log = [] }
    for row in 0 .. side {
        board.rows += [[]]
        for column in 0 .. side {
            board.rows[row] += [row + column]
        }
    }
    for row in 0 .. side {
        for column in 0 .. side {
            board.rows[row][column] = board.rows[row][column] * 3
            board.log += [row]
        }
    }
    var total = length(board.log)
    for row in board.rows {
        total = (total + checksum(row)) % 1000003
    }
    return total
}

/// A copy taken part way keeps what it had, however the original goes on.
function snapshot(count: Int64) -> Int64
effects { pure }
{
    var values: List<Int64> = []
    for index in 0 .. count {
        values += [index]
    }
    let before = values
    for index in 0 .. count {
        values[index] = 0
    }
    values += [7]
    return (checksum(before) + checksum(values) + length(before)) % 1000003
}

/// The value main prints.
public function launch(count: Int64) -> Int64
effects { pure }
{
    return (flat(count) + 3 * records(count) + 5 * nested(count / 500) + 7 * snapshot(count))
        % 1000003
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, count: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(count)) + "\n")
    return 0
}
