module programs.legacy_text_literal_equality

@entry
public function launch() -> Int64 effects { pure } {
    let empty = ""
    let hello = "hello"
    let copied = hello
    let same = "same"
    let equal = copied == hello && same == "same"
    let different = "ab" != "ac"
    return if equal && different { 1 } else { 0 }
}
