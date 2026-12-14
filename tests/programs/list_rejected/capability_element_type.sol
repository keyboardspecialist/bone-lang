module programs.list_rejected.capability_element_type

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

function count(consoles: List<capability Console>) -> Int64 effects { pure } { return 0 }

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return a
}
