module programs.fail_first_failure_wins

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { panic } {
    let quotient = a / b
    panic "never reached when the division fails"
}
