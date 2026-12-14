module programs.failure_function_types

enum QuotaError {
    exceeded(by: Int64),
}

record Plan {
    pricing: function(Int64) -> Int64 effects { fails<QuotaError> },
    limit: Int64,
}

function metered(units: Int64) -> Int64 effects { fails<QuotaError> }
fails { QuotaError.exceeded(units - 100) when units > 100 }
{
    return units * 3
}

function flat(units: Int64) -> Int64 effects { fails<QuotaError> } {
    return 50
}

function choose(cheap: Bool) -> function(Int64) -> Int64 effects { fails<QuotaError> } {
    if cheap { return flat }
    return metered
}

function bill(pricing: function(Int64) -> Int64 effects { fails<QuotaError> }, units: Int64) -> Int64
effects { fails<QuotaError> } {
    return try pricing(units)
}

/// The value main prints.
public function launch(units: Int64, mode: Int64) -> Int64 effects { fails<QuotaError> } {
    let plan = Plan { pricing = choose(mode == 1), limit = 100 }
    let pricing: function(Int64) -> Int64 effects { fails<QuotaError> } = plan.pricing
    if mode == 2 { return try bill(pricing, units) }
    return try pricing(units) recover { exceeded(by) => 0 - by }
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, units: Int64, mode: Int64) -> Int64
effects { console.write<console>, fails<QuotaError> } {
    console.write(to_text(try launch(units, mode)) + "\n")
    return 0
}
