module programs.trait_method_recursion

trait Counter {
    function read(self: borrow Self) -> Int64 effects { pure }
    function bump(self: inout Self) -> () effects { pure }
}

implementation Counter for Int64 {
    function read(self: borrow Self) -> Int64 effects { pure }
    decreases { self }
    {
        if self == 0 { return 42 } else {
            let next = self - 1
            return next.read()
        }
    }
    function bump(self: inout Self) -> () effects { pure }
    decreases { self }
    {
        if self > 0 {
            var next = self - 1
            inout next.bump()
            self = next
        } else { () }
    }
}

@entry
public function launch() -> Int64 effects { pure } {
    let depth = 5
    var counter = 5
    inout counter.bump()
    return depth.read() + counter
}
