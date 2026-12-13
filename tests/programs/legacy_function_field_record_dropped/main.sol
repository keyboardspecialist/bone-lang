module programs.legacy_function_field_record_dropped

record Pair {
    left: function() -> Int64 effects { pure },
    right: Text,
}

function answer() -> Int64 effects { pure } { return 42 }

@entry
public function launch() -> Int64 effects { pure } {
    let exact = answer
    let pair = Pair { left = exact, right = "ignored" }
    return 42
}
