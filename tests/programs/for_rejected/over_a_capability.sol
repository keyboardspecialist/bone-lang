module programs.for_rejected.over_a_capability

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function launch(console: capability Console) -> () effects { console.write<console> } {
    for x in console { }
}
