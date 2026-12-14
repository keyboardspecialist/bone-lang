module programs.enum_fieldless_match

enum Direction {
    north,
    east,
    south,
    west,
}

function turn(direction: Direction) -> Direction effects { pure } {
    return match direction {
        north => Direction.east
        east => Direction.south
        south => Direction.west
        west => Direction.north
    }
}

function code(direction: Direction) -> Int64 effects { pure } {
    return match direction {
        north => 1
        east => 2
        south => 3
        west => 4
    }
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var direction = Direction.north
    var count = 0
    while count < a decreases { a - count } {
        direction = turn(direction)
        count += 1
    }
    if direction == Direction.north { return 100 + code(direction) + b }
    return code(direction) + b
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
