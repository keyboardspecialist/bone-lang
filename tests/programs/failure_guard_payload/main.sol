module programs.failure_guard_payload

enum ParseError {
    too_long(by: Int64),
    bad_char(position: Int64, code: Int64),
}

record Limit {
    requested: Int64,
    allowed: Int64,
}

type Cents = distinct Int64

function excess(value: Int64, limit: Int64) -> Int64 effects { pure } {
    return value - limit
}

// The first error expression calls a pure helper; the second builds two payload fields.
function check_length(length: Int64, limit: Int64) -> Int64
effects { fails<ParseError> }
fails {
    ParseError.too_long(excess(length, limit)) when length > limit
    ParseError.bad_char(0 - length, limit) when length < 0
}
{
    return length
}

function reserve(requested: Int64, allowed: Int64) -> Int64
effects { fails<Limit> }
fails { Limit { requested = requested, allowed = allowed } when requested > allowed }
{
    return allowed - requested
}

function status_code(status: Int64) -> () effects { fails<Int64> }
fails { status * 100 when status >= 4 }
{
}

function describe(code: Int64, fallback: Text) -> Int64
effects { fails<Text> }
fails {
    "negative" when code < 0
    fallback when code == 0
}
{
    return code
}

// A new line with a `when` is the next guard, also when its error begins with ( or -.
function ordered(low: Int64, high: Int64) -> Int64
effects { fails<(Int64, Int64)>, fails<Text> }
fails {
    "equal" when low == high
    (high, low) when low > high
}
{
    return high - low
}

function charge(amount: Int64) -> Int64
effects { fails<Cents> }
fails { Cents(amount - 100) when amount > 100 }
{
    return amount
}

// No effects clause: the private function gains fails<Text> from its guard.
function inferred(value: Int64) -> Int64
fails { "too small" when value < 1 }
{
    return value
}

function length_code(value: Int64) -> Int64 effects { pure } {
    return try check_length(value, 10) recover {
        too_long(by) => 0 - by
        bad_char(position, code) => 0 - position * 1000 - code
    }
}

function limit_code(value: Int64) -> Int64 effects { pure } {
    return try reserve(value, 50) recover {
        Limit { requested, allowed } => 0 - requested * 1000 - allowed
    }
}

function status_value(value: Int64) -> Int64 effects { pure } {
    var observed = 0
    try status_code(value) recover {
        code: Int64 => { observed = code }
    }
    return observed
}

function description_code(value: Int64) -> Int64 effects { pure } {
    return try describe(value, "zero") recover {
        message: Text => {
            if message == "negative" { 0 - 1 }
            else if message == "zero" { 0 - 2 }
            else { 0 - 3 }
        }
    }
}

function order_code(value: Int64) -> Int64 effects { pure } {
    return try ordered(value, 5) recover {
        (first, second) => 0 - first * 100 - second
        Text => 0 - 1
    }
}

function charge_code(value: Int64) -> Int64 effects { pure } {
    return try charge(value) recover {
        over: Cents => {
            if over == Cents(25) { 0 - 25 }
            else { 0 - 1 }
        }
    }
}

function inferred_code(value: Int64) -> Int64 effects { pure } {
    return try inferred(value) recover {
        message: Text => {
            if message == "too small" { 0 - 1 } else { 0 - 2 }
        }
    }
}

// Each line begins with -: a new line with a `when` starts the next guard,
// it is not subtracted from the condition before it.
function sign(value: Int64) -> Bool
effects { fails<Int64> }
fails {
    -1 when value < 0
    -2 when value > 100
}
{
    return value > 0
}

function sign_code(value: Int64) -> Int64 effects { pure } {
    return try sign(value) recover {
        positive: Bool => if positive { 1 } else { 0 }
        code: Int64 => code
    }
}

// rule selects the guarded function; value is its argument
/// The value main prints.
public function launch(rule: Int64, value: Int64) -> Int64 effects { pure } {
    if rule == 1 { return length_code(value) }
    if rule == 2 { return limit_code(value) }
    if rule == 3 { return status_value(value) }
    if rule == 4 { return description_code(value) }
    if rule == 5 { return order_code(value) }
    if rule == 6 { return charge_code(value) }
    if rule == 8 { return sign_code(value) }
    return inferred_code(value)
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, rule: Int64, value: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(rule, value)) + "\n")
    return 0
}
