module programs.refined_fails_rejected.try_in_predicate

enum MoneyError {
    negative,
    too_large(amount: Int64),
}

type Cents = refined Int64 where self >= 0 fails MoneyError.negative
type Plain = refined Int64 where self >= 0
type UserId = distinct Int64

type Wrapped = refined Int64 where (try Cents(self) recover { MoneyError => Cents(0) }).value >= 0

@entry
public function launch(value: Int64) -> Int64 effects { pure } {
    return 0
}
