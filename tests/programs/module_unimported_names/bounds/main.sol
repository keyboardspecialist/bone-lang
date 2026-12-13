module bounds.main

function measure<T: Measure>(value: T) -> Int64 effects { pure } {
    return value.size()
}

implementation Measure for Int64 {
    function size(self: Self) -> Int64 effects { pure } {
        return self
    }
}

@entry
public function launch() -> Int64 effects { pure } {
    return 0
}
