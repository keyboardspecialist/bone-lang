module programs.contract_on_entry

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure }
requires { a >= 0 }
ensures { result >= 0 && result <= old(a) }
{
    return a - b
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
