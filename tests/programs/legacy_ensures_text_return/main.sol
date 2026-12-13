module programs.legacy_ensures_text_return

function checked() -> Text effects { pure } ensures { true } {
    return "text"
}

@entry
public function launch() -> Int64 effects { pure } {
    return if checked() == "text" { 42 } else { 0 }
}
