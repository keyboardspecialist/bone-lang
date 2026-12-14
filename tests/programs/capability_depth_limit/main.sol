module programs.capability_depth_limit

capability Walker {
    function probe(remaining: Int64) -> Int64 effects { pure } {
        if remaining == 0 { return 0 }
        return 1
    }
}

function walk(walker: borrow capability Walker, remaining: Int64) -> Int64 effects { pure } decreases { remaining } {
    if walker.probe(remaining) == 0 { return 0 }
    return 1 + walk(walker, remaining - 1)
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> } {
    let walker = Walker {}
    if walk(walker, 20) == 20 { console.write("within limit\n") }
    if walk(walker, 200) == 200 { console.write("deeper\n") }
}
