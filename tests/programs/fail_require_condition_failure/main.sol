module programs.fail_require_condition_failure

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    require 100 / a > b else { return 0 }
    return 1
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
