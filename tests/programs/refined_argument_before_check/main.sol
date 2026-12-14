module programs.refined_argument_before_check

type Small = refined Int64 where self < 10

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let value = Small(100 / a + b)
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
