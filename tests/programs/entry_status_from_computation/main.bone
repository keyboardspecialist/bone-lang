module programs.entry_status_from_computation

function triangle(count: Int64) -> Int64 effects { pure } decreases { count } {
    if count == 0 { return 0 } else { return count + triangle(count - 1) }
}

@entry
public function launch() -> Int64 effects { pure } {
    return triangle(6)
}
