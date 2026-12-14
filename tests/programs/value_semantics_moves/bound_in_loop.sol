module programs.value_semantics_moves.bound_in_loop

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    let write = console.write
    var rounds = 0
    while rounds < 2 decreases { 2 - rounds } {
        write("line\n")
        rounds += 1
    }
}
