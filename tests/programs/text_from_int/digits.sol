module programs.text_from_int.digits

// The number of characters in the decimal form of value.
@entry
public function launch(value: Int64) -> Int64 effects { pure } {
    return length(to_text(value))
}
