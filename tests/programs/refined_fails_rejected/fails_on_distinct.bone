module programs.refined_fails_rejected.fails_on_distinct

enum MoneyError {
    negative,
    too_large(amount: Int64),
}

type Cents = refined Int64 where self >= 0 fails MoneyError.negative
type Plain = refined Int64 where self >= 0
type UserId = distinct Int64

type Bad = distinct Int64 fails MoneyError.negative

@entry
public function launch(value: Int64) -> Int64 effects { pure } {
    return 0
}
