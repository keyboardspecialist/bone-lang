module programs.quantifier_rejected.effectful_call

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

function noisy(console: borrow capability Console, x: Int64) -> Bool effects { console.write<console> } {
    console.write("seen\n")
    return x > 0
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    let xs = [1, 2]
    if all x in xs { noisy(console, x) } { console.write("all\n") }
}
