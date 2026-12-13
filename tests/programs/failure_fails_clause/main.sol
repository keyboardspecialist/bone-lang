module programs.failure_fails_clause

enum Shortage {
    overdrawn(short: Int64),
}

enum StockError {
    sold_out,
}

enum StoreError {
    missing,
    timeout,
    corrupt,
}

enum ShipError {
    overweight,
    too_far,
}

enum TankError {
    empty,
    overflow,
}

function withdraw(balance: Int64, amount: Int64) -> Int64
effects { fails<Shortage> }
fails { overdrawn(short) when balance < amount }
{
    if balance <= amount { fail Shortage.overdrawn(amount - balance) }
    return balance - amount
}

function reserve(stock: Int64, wanted: Int64) -> Int64
effects { fails<StockError> }
fails { sold_out when stock == 0 }
{
    if wanted > 5 && stock == 0 { fail StockError.sold_out }
    return stock - wanted
}

function fetch(key: Int64) -> Int64
effects { fails<StoreError> }
fails {
    missing when key < 0
    timeout
}
{
    if key < 0 { fail StoreError.missing }
    if key % 7 == 0 { fail StoreError.timeout }
    if key == 13 { fail StoreError.corrupt }
    return key * 2
}

function ship(weight: Int64, distance: Int64) -> Int64
effects { fails<ShipError> }
fails {
    overweight when weight > 100
    too_far when distance > 1000
    ShipError when weight > 100 || distance > 1000
}
{
    if weight > 100 || distance > 1000 && weight > 50 { fail ShipError.overweight }
    if distance > 1000 { fail ShipError.too_far }
    return weight * distance
}

function pour(level: inout Int64, amount: Int64) -> Int64
effects { fails<TankError> }
fails { empty when level == 0 }
{
    if level == 0 { fail TankError.empty }
    if level < amount { level = 0 } else { level -= amount }
    return level
}

function top_up(level: inout Int64, amount: Int64) -> Int64
effects { fails<TankError> }
fails { overflow when level + amount > 100 }
{
    level += amount
    if level > 100 { fail TankError.overflow }
    return level
}

@entry
public function launch(rule: Int64, input: Int64) -> Int64 effects { pure } {
    if rule == 1 {
        return try withdraw(100, input) recover { overdrawn(short) => 0 - short }
    }
    if rule == 2 {
        return try reserve(input / 100, input % 100) recover { sold_out => 0 - 1 }
    }
    if rule == 3 {
        return try fetch(input) recover {
            missing => 0 - 1
            timeout => 0 - 2
            corrupt => 0 - 3
        }
    }
    if rule == 4 {
        return try ship(input / 10000, input % 10000) recover {
            overweight => 0 - 1
            too_far => 0 - 2
        }
    }
    var level = input
    if rule == 5 {
        let left = try pour(level, 10) recover { TankError => { return 0 - 1 - level } }
        return level * 1000 + left
    }
    let filled = try top_up(level, 30) recover { TankError => { return 0 - 1 - level } }
    return level * 1000 + filled
}
