module programs.refined_fails_rejected.undeclared_error

enum MoneyError {
    negative,
    too_large(amount: Int64),
}

type Cents = refined Int64 where self >= 0 fails MoneyError.negative
type Plain = refined Int64 where self >= 0
type UserId = distinct Int64

function f(value: Int64) -> Int64 effects { pure } {
    return (try Cents(value)).value
}

@entry
public function launch(value: Int64) -> Int64 effects { pure } {
    return 0
}
