module diffs.types

public record Shape {
    width: Int64,
    depth: Int64,
}

public record Ordered {
    second: Int64,
    first: Int64,
}

public enum Color {
    red,
    green,
    blue,
}

public open enum Mode {
    fast,
    slow,
}

public type Small = refined Int64 where self > 0 && self < 100

public type Identifier = distinct Text

public record Same {
    value: Int64,
}
