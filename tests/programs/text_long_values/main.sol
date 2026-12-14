module programs.text_long_values

// piece repeated 2^doublings times.
function doubled(piece: Text, doublings: Int64) -> Text effects { pure }
requires { doublings >= 0 }
ensures { length(result) == length(piece) * power(doublings) }
{
    var text = piece
    var left = doublings
    while left > 0 decreases { left } {
        text += text
        left -= 1
    }
    return text
}

function power(exponent: Int64) -> Int64 effects { pure } {
    var result = 1
    var left = exponent
    while left > 0 decreases { left } {
        result *= 2
        left -= 1
    }
    return result
}

function parsed(text: Text) -> Int64 effects { pure } {
    return match to_int(text) {
        some(value) => value
        none => 0 - 1
    }
}

/// The value main prints.
public function launch(selector: Int64, doublings: Int64) -> Int64 effects { pure } {
    let long = doubled("aé😀", doublings)
    if selector == 0 { return length(long) }
    // Two long texts that differ only in their last character.
    if selector == 1 {
        var result = 0
        if long + "a" < long + "b" { result += 1 }
        if long + "a" != long + "b" { result += 10 }
        if long + "a" == doubled("aé😀", doublings) + "a" { result += 100 }
        if long < long + "" + "a" { result += 1000 }
        return result
    }
    // Thousands of leading zeros are still a number; one more digit is not.
    let zeros = doubled("0", doublings)
    if selector == 2 { return parsed(zeros + "42") }
    if selector == 3 { return parsed("-" + zeros + "9223372036854775808") }
    return parsed("1" + zeros)
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, selector: Int64, doublings: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(selector, doublings)) + "\n")
    return 0
}
