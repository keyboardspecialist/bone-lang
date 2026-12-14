module example.invoice

/// The value main prints.
public function launch(subtotal: Int64, discount: Int64) -> Int64 effects { pure }
    requires { subtotal >= 0 }
    ensures { result >= 0 }
{
    return subtotal - discount
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, subtotal: Int64, discount: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(subtotal, discount)) + "\n")
    return 0
}
