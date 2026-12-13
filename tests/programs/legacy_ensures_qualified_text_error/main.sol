module programs.legacy_ensures_qualified_text_error

function checked() -> Int64 effects { fails<Text> } ensures {
    result == 42
} fails {
    Text
} {
    return 42
}

@entry
public function launch() -> Int64 effects { pure } {
    let value = try checked() recover { Text => 0 }
    return if value == 42 { 42 } else { 0 }
}
