module shapes

public trait Area {
    function area(self: Self) -> Int64 effects { pure }
}

public record Square {
    side: Int64,
}

implementation Area for Square {
    function area(self: Self) -> Int64 effects { pure } {
        return self.side * self.side
    }
}

function hidden() -> Int64 effects { pure } {
    return 1
}
