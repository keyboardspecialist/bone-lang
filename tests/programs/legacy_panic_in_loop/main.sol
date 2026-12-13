module programs.legacy_panic_in_loop

@entry
public function launch(count: Int64) -> Int64 effects { panic } {
    if count < 0 { panic "" } else { () }
    var current = 0
    while current < count decreases { count - current } {
        current += 1
        if current > 2 { panic "too many" } else { () }
    }
    return current
}
