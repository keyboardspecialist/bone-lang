module programs.legacy_loop_then_divide_helper

function helper(value: Int64) -> Int64 effects { pure } { return value }

@entry
public function launch(count: Int64) -> Int64 effects { pure } {
    var current = 0
    while current < count decreases { count - current } {
        current += 1
    }
    return helper(42 / count)
}
