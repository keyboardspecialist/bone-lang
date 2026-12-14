module programs.contract_ensures_on_every_return

function classify(kind: Int64, value: Int64) -> Int64 effects { pure }
ensures { result >= 0 }
{
    if kind == 1 { return 1 } else { () }
    if kind == 2 { return 0 - 2 } else { () }
    if kind == 3 { 0 - 3 } else { value }
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return classify(a, b)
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
