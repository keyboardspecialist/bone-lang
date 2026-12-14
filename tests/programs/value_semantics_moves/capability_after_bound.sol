module programs.value_semantics_moves.capability_after_bound

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

// Taking the operation moves the capability it is bound to.
@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    let write = console.write
    console.write("direct\n")
    write("bound\n")
}
