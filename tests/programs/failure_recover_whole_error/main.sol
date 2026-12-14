module programs.failure_recover_whole_error

enum InventoryError {
    out_of_stock(sku: Int64),
    unknown_sku,
    locked(until: Int64),
}

record Shortage {
    sku: Int64,
    missing: Int64,
}

function reserve(sku: Int64, count: Int64) -> Int64
effects { fails<InventoryError>, fails<Shortage> }
fails {
    InventoryError.unknown_sku when sku <= 0
    InventoryError.locked(sku * 10) when sku > 900
    InventoryError.out_of_stock(sku) when count == 0
    Shortage { sku = sku, missing = count - 10 } when count > 10
}
{
    return count
}

// The enum binding is the only arm for InventoryError; Shortage propagates.
function enum_bound(sku: Int64, count: Int64) -> Int64 effects { fails<Shortage> } {
    return try reserve(sku, count) recover {
        error: InventoryError => {
            if error == InventoryError.unknown_sku { 0 - 1 } else { 0 - 2 }
        }
    }
}

// The record binding is the only arm for Shortage; InventoryError propagates.
function record_bound(sku: Int64, count: Int64) -> Int64 effects { fails<InventoryError> } {
    return try reserve(sku, count) recover {
        shortage: Shortage => 0 - shortage.sku * 100 - shortage.missing
    }
}

// One variant is recovered, the rest of the enum is raised again.
function out_of_stock_is_zero(sku: Int64, count: Int64) -> Int64
effects { fails<InventoryError>, fails<Shortage> } {
    return try reserve(sku, count) recover {
        out_of_stock(_) => 0
        other: InventoryError => { fail other }
    }
}

// A guarded binding, then an unguarded one for the same type.
function shortage_size(sku: Int64, count: Int64) -> Int64 effects { fails<InventoryError> } {
    return try reserve(sku, count) recover {
        large: Shortage if large.missing > 5 => 0 - 1000 - large.missing
        small: Shortage => 0 - small.missing
    }
}

function even_code(code: Int64) -> Bool
effects { fails<Int64> }
fails { code * 2 when code > 50 }
{
    return code == 2 * (code / 2)
}

function lookup(key: Int64) -> Bool
effects { fails<Text> }
fails {
    "missing" when key < 0
    "reserved" when key == 0
}
{
    return key > 10
}

// Two instances of Option are two error types.
function parse(kind: Int64) -> Int64
effects { fails<Option<Int64>>, fails<Option<Text>> }
fails {
    Option.some(kind) when kind > 100
    Option.some("negative") when kind < 0
}
{
    return kind
}

function ping(up: Bool) -> Int64
effects { fails<()> }
fails { () when up == false }
{
    return 1
}

function bool_code(value: Bool) -> Int64 effects { pure } {
    if value { return 1 }
    return 0
}

// The bound Int64 is compared after arithmetic.
function int64_bound(code: Int64) -> Int64 effects { pure } {
    let even = try even_code(code) recover { doubled: Int64 => doubled + 1 > 200 }
    return bool_code(even)
}

function text_bound(key: Int64) -> Int64 effects { pure } {
    let large = try lookup(key) recover { message: Text => message == "reserved" }
    return bool_code(large)
}

function option_bound(kind: Int64) -> Int64 effects { pure } {
    return try parse(kind) recover {
        number: Option<Int64> => {
            match number {
                some(value) => 0 - value
                none => 0
            }
        }
        text: Option<Text> => {
            if text == Option.some("negative") { 0 - 1 } else { 0 - 2 }
        }
    }
}

function unit_bound(up: Bool) -> Int64 effects { pure } {
    return try ping(up) recover {
        nothing: () => {
            if nothing == () { 0 - 1 } else { 0 - 2 }
        }
    }
}

// rule 1-4: reserve(sku, 5) through enum_bound, record_bound, out_of_stock_is_zero, shortage_size
// rule 5-8: reserve(1, count) through the same four functions
// rule 9: even_code(value); 10: lookup(value); 11: parse(value); 12: ping(value == 1)
/// The value main prints.
public function launch(rule: Int64, value: Int64) -> Int64
effects { fails<InventoryError>, fails<Shortage> } {
    if rule == 1 { return try enum_bound(value, 5) }
    if rule == 2 { return try record_bound(value, 5) }
    if rule == 3 { return try out_of_stock_is_zero(value, 5) }
    if rule == 4 { return try shortage_size(value, 5) }
    if rule == 5 { return try enum_bound(1, value) }
    if rule == 6 { return try record_bound(1, value) }
    if rule == 7 { return try out_of_stock_is_zero(1, value) }
    if rule == 8 { return try shortage_size(1, value) }
    if rule == 9 { return int64_bound(value) }
    if rule == 10 { return text_bound(value) }
    if rule == 11 { return option_bound(value) }
    return unit_bound(value == 1)
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, rule: Int64, value: Int64) -> Int64
effects { console.write<console>, fails<InventoryError>, fails<Shortage> } {
    console.write(to_text(try launch(rule, value)) + "\n")
    return 0
}
