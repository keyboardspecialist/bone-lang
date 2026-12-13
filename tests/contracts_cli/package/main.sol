module contracts.main

use contracts.orders.Count

capability Console {
    function write(value: Text) -> ()
    effects { console.write<Self> }
}

capability QuietConsole derives_from source: capability Console {
    function write(value: Text) -> ()
    effects { console.write<Self> } {
        source.write(value)
    }
}

private function banner() -> Text effects { pure } {
    return "orders\n"
}

@entry
public function launch(console: capability Console) -> Int64
effects { console.write<console> }
{
    console.write(banner())
    return 0
}

test "banner names the program" banner() == "orders\n"
