module programs.prelude_own_declarations_win.own_console

// A capability named Console hides the prelude's. It is an ordinary
// capability of this program, with the same operation as the host's, and
// the host does not supply it: the program does not start.
capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console) -> ()
effects { console.write<console> } {
    console.write("must not run\n")
}
