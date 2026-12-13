module programs.legacy_console_unused_operation_declared

capability Console {
    function write(value: Text) -> ()
    effects { console.write<Self> }

    function probe(value: Text) -> ()
    effects { console.probe<Self> }
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    console.write("subset")
}
