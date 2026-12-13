module programs.enum_variant_order_and_tags

enum Level {
    low,
    medium(weight: Int64),
    high,
    extreme(weight: Int64, label: Text),
}

function rank(level: Level) -> Int64 effects { pure } {
    return match level {
        extreme(weight, label) => if label == "x" { 400 + weight } else { 0 }
        high => 300
        medium(weight) => 200 + weight
        low => 100
    }
}

function make(kind: Int64, weight: Int64) -> Level effects { pure } {
    if kind == 0 { return Level.low }
    if kind == 1 { return Level.medium(weight) }
    if kind == 2 { return Level.high }
    return Level.extreme(weight, "x")
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return rank(make(a, b))
}
