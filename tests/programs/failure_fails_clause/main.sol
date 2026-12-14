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
fails { Shortage.overdrawn(amount - balance) when balance < amount }
{
    return balance - amount
}

function reserve(stock: Int64, wanted: Int64) -> Int64
effects { fails<StockError> }
fails { StockError.sold_out when stock == 0 }
{
    return stock - wanted
}

function fetch(key: Int64) -> Int64
effects { fails<StoreError> }
fails {
    StoreError.missing when key < 0
    timeout
}
{
    if key % 7 == 0 { fail StoreError.timeout }
    if key == 13 { fail StoreError.corrupt }
    return key * 2
}

function ship(weight: Int64, distance: Int64) -> Int64
effects { fails<ShipError> }
fails {
    ShipError.overweight when weight > 100
    ShipError.too_far when distance > 1000
}
{
    return weight * distance
}

function pour(level: inout Int64, amount: Int64) -> Int64
effects { fails<TankError> }
fails { TankError.empty when level == 0 }
{
    if level < amount { level = 0 } else { level -= amount }
    return level
}

function top_up(level: inout Int64, amount: Int64) -> Int64
effects { fails<TankError> }
fails { TankError.overflow when level + amount > 100 }
{
    level += amount
    return level
}

/// The value main prints.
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

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, rule: Int64, input: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(rule, input)) + "\n")
    return 0
}
