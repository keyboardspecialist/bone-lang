module programs.text_ordering_unicode

// -1, 0 or 1 as left orders before, equal to or after right.
function compare(left: Text, right: Text) -> Int64 effects { pure }
ensures { result == 0 - reverse(right, left) }
{
    if left < right { return 0 - 1 }
    if left > right { return 1 }
    return 0
}

function reverse(left: Text, right: Text) -> Int64 effects { pure } {
    if left < right { return 0 - 1 }
    if left > right { return 1 }
    return 0
}

function pair(selector: Int64) -> (Text, Text) effects { pure } {
    // ASCII sorts before every multi-byte character.
    if selector == 0 { return ("z", "é") }
    // U+00E9 (2 bytes) before U+20AC (3 bytes) before U+1F600 (4 bytes).
    if selector == 1 { return ("é", "€") }
    if selector == 2 { return ("€", "😀") }
    // U+FF61 sorts before U+1F600 by code point, unlike UTF-16 code unit order.
    if selector == 3 { return ("｡", "😀") }
    // Precomposed U+00E9 and e + combining U+0301 are different texts.
    if selector == 4 { return ("é", "é") }
    // A common prefix, then the longer one is greater.
    if selector == 5 { return ("日本", "日本語") }
    // The first differing character decides, whatever follows.
    if selector == 6 { return ("éz", "ê") }
    // Same characters, same text.
    if selector == 7 { return ("naïve 😀", "naïve " + "😀") }
    // Two characters with the same first byte (0xC3).
    if selector == 8 { return ("ÿ", "À") }
    return ("😁", "😀")
}

/// The value main prints.
public function launch(selector: Int64) -> Int64 effects { pure } {
    let texts = pair(selector)
    return compare(texts.0, texts.1)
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
