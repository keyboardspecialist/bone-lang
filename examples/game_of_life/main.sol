module examples.game_of_life

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

// The fixed 5x5 board is packed row by row, least significant cell first.
// A cell's weight is 2^(5 * y + x); division and remainder read its bit.
function cell(board: Int64, weight: Int64) -> Int64 effects { pure } {
    return (board / weight) % 2
}

function neighbors(board: Int64, x: Int64, y: Int64, weight: Int64) -> Int64
effects { pure } {
    var count = 0
    // A row is five bits wide. Test boundaries before using each neighbor.
    if y > 0 && x > 0 {
        count += cell(board, weight / 64)
    } else {
        ()
    }
    if y > 0 {
        count += cell(board, weight / 32)
    } else {
        ()
    }
    if y > 0 && x < 4 {
        count += cell(board, weight / 16)
    } else {
        ()
    }
    if x > 0 {
        count += cell(board, weight / 2)
    } else {
        ()
    }
    if x < 4 {
        count += cell(board, weight * 2)
    } else {
        ()
    }
    if y < 4 && x > 0 {
        count += cell(board, weight * 16)
    } else {
        ()
    }
    if y < 4 {
        count += cell(board, weight * 32)
    } else {
        ()
    }
    if y < 4 && x < 4 {
        count += cell(board, weight * 64)
    } else {
        ()
    }
    return count
}

function next_generation(board: Int64) -> Int64 effects { pure } {
    var next = 0
    var weight = 1
    var y = 0
    while y < 5 decreases { 5 - y } {
        var x = 0
        while x < 5 decreases { 5 - x } {
            let count = neighbors(board, x, y, weight)
            // B3/S23: birth with three; survive with two or three.
            if count == 3 || (count == 2 && cell(board, weight) == 1) {
                next += weight
            } else {
                ()
            }
            weight *= 2
            x += 1
        }
        y += 1
    }
    return next
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> } {
    // Glider: (1,0), (2,1), (0,2), (1,2), (2,2).
    var board = 2 + 128 + 1024 + 2048 + 4096
    var generation = 0
    while generation < 5 decreases { 5 - generation } {
        var remaining = board
        var y = 0
        while y < 5 decreases { 5 - y } {
            var x = 0
            while x < 5 decreases { 5 - x } {
                if remaining % 2 == 1 {
                    console.write("#")
                } else {
                    console.write(".")
                }
                remaining = remaining / 2
                x += 1
            }
            console.write("\n")
            y += 1
        }
        generation += 1
        if generation < 5 {
            console.write("\n")
            board = next_generation(board)
        } else {
            ()
        }
    }
}
