module programs.failure_operands_and_blocks

enum InputError {
    missing,
    invalid(code: Int64),
}

enum Report {
    rejected(code: Int64),
}

function parse(code: Int64) -> Int64 effects { fails<InputError> } {
    require code != 0 else { fail InputError.missing }
    require code > 0 else { fail InputError.invalid(code) }
    return code * 2
}

function scaled(code: Int64, factor: Int64) -> Int64 effects { fails<InputError> } {
    var total = 0
    {
        let label = "scratch"
        total = try parse(code)
        if factor == 0 { fail InputError.invalid(0 - 99) }
    }
    return total * factor
}

function parse_twice(code: Int64, factor: Int64) -> Int64 effects { fails<InputError> } {
    return try scaled(try parse(code), factor) recover {
        InputError => 0
    }
}

function report(code: Int64) -> Int64 effects { fails<Report> } {
    fail Report.rejected(try parse(code) recover {
        missing => 0 - 1
        invalid(given) => given
    })
}

/// The value main prints.
public function launch(mode: Int64, code: Int64) -> Int64
effects { fails<InputError>, fails<Report> } {
    if mode == 1 { return try scaled(code, 3) }
    if mode == 2 { return try scaled(code, 0) }
    if mode == 3 {
        return 1 + try parse(code) recover { missing => 100, invalid(given) => given } * 2
    }
    if mode == 4 { return try parse_twice(code, 2) }
    if mode == 5 { return try parse_twice(code, 0) }
    return try report(code)
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, mode: Int64, code: Int64) -> Int64
effects { console.write<console>, fails<InputError>, fails<Report> } {
    console.write(to_text(try launch(mode, code)) + "\n")
    return 0
}
