module programs.refined_predicate_failure

type Ratio = refined Int64 where 100 / self > 1

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let ratio = Ratio(a)
    return b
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
