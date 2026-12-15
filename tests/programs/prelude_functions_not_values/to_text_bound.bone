module programs.prelude_functions_not_values.to_text_bound

record Holder {
    count: function(Text) -> Int64 effects { pure },
}

function apply(f: function(Text) -> Int64 effects { pure }, text: Text) -> Int64 effects { pure } {
    return f(text)
}

@entry
public function launch(value: Int64) -> Int64 effects { pure } {
    let f = to_text
    return 0
}
