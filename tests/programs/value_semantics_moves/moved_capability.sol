module programs.value_semantics_moves.moved_capability

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

function finish(console: capability Console) -> () effects { console.write<console> } {
    console.write("done\n")
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    finish(console)
    console.write("again\n")
}
