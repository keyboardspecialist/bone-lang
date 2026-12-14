module programs.fail_panic_message_from_variable

/// The value main prints.
public function launch(total: Int64, units: Int64) -> Int64 effects { panic } {
    require units > 0 else {
        let message = "units must be positive"
        panic message
    }
    return total / units
}

@entry
public function main(console: capability Console, total: Int64, units: Int64) -> Int64
effects { console.write<console>, panic } {
    console.write(to_text(launch(total, units)) + "\n")
    return 0
}
