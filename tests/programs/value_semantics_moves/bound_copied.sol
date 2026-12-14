module programs.value_semantics_moves.bound_copied

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    let write = console.write
    let again = write
    write("first\n")
}
