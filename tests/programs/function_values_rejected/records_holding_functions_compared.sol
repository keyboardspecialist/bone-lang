module programs.function_values_rejected.records_holding_functions_compared

record Rule {
    apply: function(Int64) -> Int64 effects { pure },
}

record Box<T> {
    item: T,
}

function identity<T>(value: T) -> T effects { pure } {
    return value
}

function double(value: Int64) -> Int64 effects { pure } { return value * 2 }
function increment(value: Int64) -> Int64 effects { pure } { return value + 1 }

@entry
public function launch(value: Int64) -> Int64 effects { pure } {
    let a = Rule { apply = double }
    if a == a { return 1 }
    return 0
}
