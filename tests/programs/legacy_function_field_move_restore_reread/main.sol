module programs.legacy_function_field_move_restore_reread

record Pair {
    left: function() -> Int64 effects { pure },
    right: Text,
}

function answer() -> Int64 effects { pure } { return 42 }

@entry
public function launch() -> Int64 effects { pure } {
    let exact = answer
    var pair = Pair { left = exact, right = "ignored" }
    let moved = pair.left
    pair.left = moved
    let reopened = pair.left
    return 42
}
