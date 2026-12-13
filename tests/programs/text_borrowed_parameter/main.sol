module programs.text_borrowed_parameter

function length_class(word: borrow Text) -> Int64 effects { pure } {
    if word == "short" { return 1 }
    return 2
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let word = if a > 0 { "short" } else { "something longer" }
    let first = length_class(word)
    let second = length_class(word)
    return first * 10 + second + b
}
