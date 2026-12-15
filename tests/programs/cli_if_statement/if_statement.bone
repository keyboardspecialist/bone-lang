module run.if_statement

function sign(value: Int64) -> Int64 effects { pure } {
    var result = 0
    if value > 0 {
        result = 1
    } else if value < 0 {
        result = -1
    }
    return result
}

@entry
public function launch() -> Int64 effects { pure } {
    var score = 0
    if sign(5) == 1 {
        score += 1
    }
    if sign(-5) == 1 {
        score += 10
    }
    if sign(0) == 0 { score += 100 }
    return score
}
