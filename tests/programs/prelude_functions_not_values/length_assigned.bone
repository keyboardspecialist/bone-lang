module programs.prelude_functions_not_values.length_assigned

record Holder {
    count: function(Text) -> Int64 effects { pure },
}

function apply(f: function(Text) -> Int64 effects { pure }, text: Text) -> Int64 effects { pure } {
    return f(text)
}

@entry
public function launch(value: Int64) -> Int64 effects { pure } {
    var f: function(Text) -> Int64 effects { pure } = apply_length
    f = length
    return f("abc")
}

function apply_length(text: Text) -> Int64 effects { pure } {
    return length(text)
}
