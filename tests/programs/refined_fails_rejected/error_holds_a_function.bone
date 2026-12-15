module programs.refined_fails_rejected.error_holds_a_function

enum MoneyError {
    negative,
    too_large(amount: Int64),
}

type Cents = refined Int64 where self >= 0 fails MoneyError.negative
type Plain = refined Int64 where self >= 0
type UserId = distinct Int64

record Holder {
    run: function(Int64) -> Int64 effects { pure },
}

function double(value: Int64) -> Int64 effects { pure } {
    return value * 2
}

type Bad = refined Int64 where self > 0 fails Holder { run = double }

@entry
public function launch(value: Int64) -> Int64 effects { pure } {
    return 0
}
