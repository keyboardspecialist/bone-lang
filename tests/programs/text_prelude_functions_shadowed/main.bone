module programs.text_prelude_functions_shadowed

// This module's own length, to_text and to_int replace the prelude's.
record Pair {
    left: Int64,
    right: Int64,
}

function length(pair: Pair) -> Int64 effects { pure } {
    return pair.right - pair.left
}

function to_text(value: Int64) -> Text effects { pure } {
    if value < 0 { return "minus" }
    return "plus"
}

function to_int(text: Text) -> Int64 effects { pure } {
    if text == "plus" { return 1 }
    return 0 - 1
}

// Unlike the prelude's, these are ordinary functions and can be values.
function apply(f: function(Text) -> Int64 effects { pure }, text: Text) -> Int64 effects { pure } {
    return f(text)
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let span = length(Pair { left = a, right = b })
    let parse = to_int
    return span * 100 + to_int(to_text(span)) * 10 + apply(parse, to_text(0 - span))
}
