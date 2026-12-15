module expression.shapes

public record Point {
    x: Int64,
    y: Int64,
}

public enum Color {
    red,
    green,
}

public trait Measure {
    function size(self: Self) -> Int64 effects { pure }
}

public function origin() -> Point effects { pure } {
    return Point { x = 0, y = 0 }
}
