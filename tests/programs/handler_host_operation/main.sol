module programs.handler_host_operation

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Quiet {
    function write(value: Text) -> () effects { pure } { return () }
}

function chatter(console: borrow capability Console) -> () effects { console.write<console> } {
    console.write("loud\n")
}

@entry
public function launch(console: capability Console, quiet: capability Quiet) -> ()
effects { console.write<console> } {
    chatter(console)
    handle console.write<console> with quiet {
        chatter(console)
        console.write("suppressed\n")
    }
    chatter(console)
}
