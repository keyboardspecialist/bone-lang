module programs.value_semantics_moves.bound_called_twice

// A bound operation carries authority: calling it moves it.
@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    let write = console.write
    write("first\n")
    write("second\n")
}
