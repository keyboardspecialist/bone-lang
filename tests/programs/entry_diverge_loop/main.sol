module programs.entry_diverge_loop

function count(limit: Int64) -> Int64 effects { diverge } {
    var index = 0
    while index < limit {
        index += 1
    }
    return index
}

@entry
public function launch() -> Int64 effects { diverge } {
    return count(200)
}
