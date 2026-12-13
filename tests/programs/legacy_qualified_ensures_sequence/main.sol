module programs.legacy_qualified_ensures_sequence

enum Failure { failed }

function checked00(value: Int64) -> Int64
effects { fails<Failure> }
ensures {
    result == value
    result > 0
    result > 1
    result > 2
}
fails {
    failed when value < 0
    failed when value < 0 - 1
    failed when value < 0 - 2
    failed when value < 0 - 3
}
{
    if value < 0 { fail Failure.failed }
    return value
}

function checked01(value: Int64) -> Int64
effects { fails<Failure> }
ensures {
    result == value
    result > 0
    result > 1
    result > 2
}
fails {
    failed when value < 0
    failed when value < 0 - 1
    failed when value < 0 - 2
    failed when value < 0 - 3
}
{
    if value < 0 { fail Failure.failed }
    return value
}

function checked02(value: Int64) -> Int64
effects { fails<Failure> }
ensures {
    result / 0 > 0
    result / 0 > 1
    result / 0 > 2
    result / 0 > 3
}
fails {
    failed when value > 0
    failed
    failed when value > 1
    failed when value > 2
}
{
    if value > 0 { fail Failure.failed }
    return value
}

function checked03(value: Int64) -> Int64
effects { fails<Failure> }
ensures {
    result / 0 > 0
    result / 0 > 1
    result / 0 > 2
    result / 0 > 3
}
fails {
    failed when value > 0
    failed
    failed when value > 1
    failed when value > 2
}
{
    if value > 0 { fail Failure.failed }
    return value
}

function second() -> Int64 effects { pure } {
    let ignored02 = try checked02(40) recover { failed => 0 }
    let ignored03 = try checked03(41) recover { failed => 0 }
    return 42
}

@entry
public function first() -> Int64 effects { pure } {
    let ignored00 = try checked00(38) recover { failed => 0 }
    let ignored01 = try checked01(39) recover { failed => 0 }
    let ignored_second = second()
    return 42
}
