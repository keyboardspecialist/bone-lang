module programs.value_semantics_moves.moved_from_borrow

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

function finish(console: capability Console) -> () effects { console.write<console> } {
    console.write("done\n")
}

function relay(console: borrow capability Console) -> () effects { console.write<console> } {
    finish(console)
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    relay(console)
}
