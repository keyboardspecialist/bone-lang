module programs.legacy_ensures_result_return

function checked() -> Int64 effects { fails<Text> } ensures { true } {
    return 42
}

@entry
public function launch() -> Int64 effects { pure } {
    let value = try checked() recover { Text => 0 }
    return if value == 42 { 42 } else { 0 }
}
