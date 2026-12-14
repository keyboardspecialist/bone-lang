module programs.list_rejected.capability_element

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function launch(console: capability Console) -> () effects { console.write<console> } {
    let consoles = [console]
}
