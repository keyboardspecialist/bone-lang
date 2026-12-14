module programs.function_values_rejected.wrong_signature_assigned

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
    var op: function(Int64) -> Int64 effects { pure } = double
    op = identity_text
    return op(value)
}

function identity_text(text: Text) -> Text effects { pure } {
    return text
}
