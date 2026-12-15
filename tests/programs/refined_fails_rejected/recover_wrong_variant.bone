module programs.refined_fails_rejected.recover_wrong_variant

enum MoneyError {
    negative,
    too_large(amount: Int64),
}

type Cents = refined Int64 where self >= 0 fails MoneyError.negative
type Plain = refined Int64 where self >= 0
type UserId = distinct Int64

enum OtherError {
    bad,
}

function f(value: Int64) -> Int64 effects { pure } {
    let cents = try Cents(value) recover {
        bad => Cents(0)
        MoneyError => Cents(1)
    }
    return cents.value
}

@entry
public function launch(value: Int64) -> Int64 effects { pure } {
    return 0
}
