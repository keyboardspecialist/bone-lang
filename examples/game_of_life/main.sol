module examples.game_of_life

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

// A board is a list of rows; a cell is 1 when it is alive and 0 when it is
// dead. A well-formed board has at least one row, every row as long as the
// first, and only 0 and 1 in its cells.
function well_formed(board: List<List<Int64>>) -> Bool effects { pure } {
    return length(board) > 0
    && all row in board {
        length(row) == length(board[0]) && all cell in row { cell == 0 || cell == 1 }
    }
}

// The cell at row and column, or 0 for a position outside the board.
function alive(board: List<List<Int64>>, row: Int64, column: Int64) -> Int64
effects { pure }
requires { well_formed(board) }
ensures { result == 0 || result == 1 }
{
    if row < 0 || row >= length(board) || column < 0 || column >= length(board[row]) {
        return 0
    }
    return board[row][column]
}

function neighbors(board: List<List<Int64>>, row: Int64, column: Int64) -> Int64
effects { pure }
requires { well_formed(board) }
ensures { result >= 0 && result <= 8 }
{
    var count = 0
    for row_offset in -1 .. 2 {
        for column_offset in -1 .. 2 {
            if row_offset != 0 || column_offset != 0 {
                count += alive(board, row + row_offset, column + column_offset)
            }
        }
    }
    return count
}

// One generation later, by the B3/S23 rule: a dead cell with three live
// neighbors is born; a live cell with two or three survives.
function step(board: List<List<Int64>>) -> List<List<Int64>>
effects { pure }
requires { well_formed(board) }
ensures {
    well_formed(result)
    length(result) == length(board)
    all row in 0 .. length(board) { length(result[row]) == length(board[row]) }
}
{
    var next: List<List<Int64>> = []
    for row in 0 .. length(board) {
        var cells: List<Int64> = []
        for column in 0 .. length(board[row]) {
            let count = neighbors(board, row, column)
            if count == 3 || (count == 2 && board[row][column] == 1) {
                cells += [1]
            } else {
                cells += [0]
            }
        }
        next += [cells]
    }
    return next
}

// One line per row: `#` for a live cell, `.` for a dead one.
function render(board: List<List<Int64>>) -> Text
effects { pure }
requires { well_formed(board) }
ensures { length(result) == sum row in board { length(row) + 1 } }
{
    var text = ""
    for row in board {
        for cell in row {
            if cell == 1 {
                text += "#"
            } else {
                text += "."
            }
        }
        text += "\n"
    }
    return text
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> } {
    var board = [
        [0, 1, 0, 0, 0],
        [0, 0, 1, 0, 0],
        [1, 1, 1, 0, 0],
        [0, 0, 0, 0, 0],
        [0, 0, 0, 0, 0],
    ]
    for generation in 0 .. 5 {
        if generation > 0 {
            console.write("\n")
            board = step(board)
        }
        console.write(render(board))
    }
}
