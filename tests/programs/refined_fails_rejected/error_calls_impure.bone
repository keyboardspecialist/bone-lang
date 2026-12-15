module programs.refined_fails_rejected.error_calls_impure

enum MoneyError {
    negative,
    too_large(amount: Int64),
}

type Cents = refined Int64 where self >= 0 fails MoneyError.negative
type Plain = refined Int64 where self >= 0
type UserId = distinct Int64

function noisy() -> MoneyError effects { panic } {
    panic "no"
}

type Bad = refined Int64 where self > 0 fails noisy()

@entry
public function launch(value: Int64) -> Int64 effects { pure } {
    return 0
}
