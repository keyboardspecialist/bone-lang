module programs.legacy_contract_quote_helpers

function per_hour(total: Int64, hours: Int64) -> Int64 effects { pure } {
    return total / hours
}

function quote(total: Int64, hours: Int64) -> Int64 effects { pure } {
    let rate = per_hour(total, hours)
    return rate + 5
}

@entry
public function launch(total: Int64, hours: Int64) -> Int64 effects { pure }
requires { total > 0 && (hours == 0 || hours <= total) }
ensures { result >= 10 && result != total } {
    if hours == 1 { return total } else { () }
    let quoted = quote(total + 1, hours)
    return quoted
}
