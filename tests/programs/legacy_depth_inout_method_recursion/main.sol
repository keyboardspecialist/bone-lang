module programs.legacy_depth_inout_method_recursion

trait Counter {
    function bump(self: inout Self) -> () effects { pure }
}

implementation Counter for Int64 {
    function bump(self: inout Self) -> () effects { pure }
    decreases { self }
    {
        if self > 0 {
            var next = self - 1
            next.bump()
            self = next
        } else { () }
    }
}

@entry
public function launch() -> Int64 effects { pure } {
    var value = 62
    value.bump()
    return value + 42
}
public function failing() -> Int64 effects { pure } { return 43 }
