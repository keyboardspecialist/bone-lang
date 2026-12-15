module programs.contract_ensures_stops_at_first_false

@entry
public function launch() -> Int64 effects { pure } ensures {
    false
    result / 0 > 0
} {
    return 42
}
