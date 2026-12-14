module programs.text_prelude_functions_shadowed.entry

// The prelude's to_text, which main.sol replaces with its own.
use programs.text_prelude_functions_shadowed.launch

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, a: Int64, b: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(a, b)) + "\n")
    return 0
}
