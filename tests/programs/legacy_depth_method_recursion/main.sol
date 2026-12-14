module programs.legacy_depth_method_recursion

trait Counter {
    function read(self: borrow Self) -> Int64 effects { diverge }
    function bump(self: inout Self) -> () effects { diverge }
}

implementation Counter for Int64 {
    function read(self: borrow Self) -> Int64 effects { diverge } {
        if self == 0 { return 42 } else {
            let next = self - 1
            return next.read()
        }
    }
    function bump(self: inout Self) -> () effects { diverge } {
        if self > 0 {
            self -= 1
            self.bump()
        } else { () }
    }
}

@entry
public function launch() -> Int64 effects { diverge } {
    let value = 62
    return value.read()
}
