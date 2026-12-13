module programs.legacy_ensures_qualified_text_error

function checked() -> Result<Int64, Text> effects { pure } ensures {
    success => result == 42
    failure => true
} {
    return ok(42)
}

@entry
public function launch() -> Int64 effects { pure } {
    let value = checked()
    return if value == ok(42) { 42 } else { 0 }
}
