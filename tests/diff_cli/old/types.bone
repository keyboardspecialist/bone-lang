module diffs.types

public record Shape {
    width: Int64,
    height: Int64,
}

public record Ordered {
    first: Int64,
    second: Int64,
}

public enum Color {
    red,
    green,
}

public type Small = refined Int64 where self > 0

public type Identifier = distinct Int64

public record Same {
    value: Int64,
}

public capability Timer {
    function elapsed() -> Int64 effects { timer.elapsed<Self> }
}

public capability FixedTimer {
    function elapsed() -> Int64 effects { pure } { return 1 }
}

public capability ZeroTimer: Timer {
    function elapsed() -> Int64 effects { pure } { return 0 }
}
