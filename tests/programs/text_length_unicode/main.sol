module programs.text_length_unicode

// length counts Unicode scalar values, not bytes and not user-perceived characters.
function count(selector: Int64) -> Int64 effects { pure } {
    if selector == 0 { return length("") }
    if selector == 1 { return length("hello") }
    // 2-byte characters
    if selector == 2 { return length("héllo") }
    if selector == 3 { return length("ÄÖÜß") }
    // 3-byte characters
    if selector == 4 { return length("日本語") }
    if selector == 5 { return length("€") }
    // 4-byte characters: one each
    if selector == 6 { return length("😀") }
    if selector == 7 { return length("𝄞𐍈") }
    // e followed by a combining acute accent: two scalar values
    if selector == 8 { return length("é") }
    // a family emoji joined with zero-width joiners: 5 scalar values
    if selector == 9 { return length("👩‍👩‍👧") }
    // escapes are one character each
    if selector == 10 { return length("\n\r\t\\\"") }
    // a flag is two regional indicators
    if selector == 11 { return length("🇨🇿") }
    return length("a" + "é" + "€" + "😀")
}

/// The value main prints.
public function launch(selector: Int64) -> Int64 effects { pure } {
    return count(selector)
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, selector: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(selector)) + "\n")
    return 0
}
