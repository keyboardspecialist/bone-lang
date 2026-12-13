module programs.legacy_loop_then_divide_requires

@entry
public function launch(count: Int64) -> Int64 effects { pure } requires { count >= 0 } {
    var current = 0
    while current < count decreases { count - current } {
        current += 1
    }
    return 42 / count
}
