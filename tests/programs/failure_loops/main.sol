module programs.failure_loops

enum GlitchError {
    glitch,
}

enum SensorError {
    sensor_off(at: Int64),
}

function reading(index: Int64, broken: Int64) -> Int64
effects { fails<GlitchError>, fails<SensorError> } {
    if index % broken == 0 { fail GlitchError.glitch }
    if index > 8 { fail SensorError.sensor_off(index) }
    return index * 10
}

function sum_readings(count: Int64, broken: Int64) -> Int64 effects { pure } {
    var index = 0
    var total = 0
    while index < count decreases { count - index } {
        index += 1
        let value = try reading(index, broken) recover {
            glitch => { continue }
            sensor_off(at) => { break }
        }
        total += value
    }
    return total * 100 + index
}

function first_good(start: Int64, broken: Int64) -> Int64 effects { fails<SensorError> } {
    var index = start
    var result = 0
    loop decreases { 20 - index } {
        result = try reading(index, broken) recover {
            glitch => {
                index += 1
                continue
            }
        }
        break
    }
    return result
}

function grid(rows: Int64, broken: Int64) -> Int64 effects { pure } {
    var row = 0
    var total = 0
    while row < rows decreases { rows - row } {
        row += 1
        var column = 0
        loop decreases { 10 - column } {
            column += 1
            total += try reading(row * column, broken) recover {
                glitch => { break }
                sensor_off(at) => {
                    if column < 3 { continue }
                    break
                }
            }
        }
    }
    return total
}

/// The value main prints.
public function launch(mode: Int64, input: Int64) -> Int64 effects { fails<SensorError> } {
    if mode == 1 { return sum_readings(input, 3) }
    if mode == 2 { return try first_good(input, 3) }
    return grid(input, 5)
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, mode: Int64, input: Int64) -> Int64
effects { console.write<console>, fails<SensorError> } {
    console.write(to_text(try launch(mode, input)) + "\n")
    return 0
}
