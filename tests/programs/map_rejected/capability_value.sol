module programs.map_rejected.capability_value

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    let m: Map<Int64, capability Console> = [:]
    return n
}
