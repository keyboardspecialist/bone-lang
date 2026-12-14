module programs.value_trait_method_precedence.not_a_field

type Cents = distinct Int64

trait Valued {
    function value(self: borrow Self) -> Int64 effects { pure }
}

implementation Valued for Cents {
    function value(self: borrow Self) -> Int64 effects { pure } {
        return 1000
    }
}

// With the method in place, .value without a call names the method, not the Int64.
@entry
public function launch(input: Int64) -> Int64 effects { pure } {
    return Cents(input).value + 1
}
