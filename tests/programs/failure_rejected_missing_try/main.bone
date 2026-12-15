module programs.failure_rejected_missing_try

enum Problem {
    bad,
}

function risky(value: Int64) -> Int64 effects { fails<Problem> } {
    if value < 0 { fail Problem.bad }
    return value
}

trait Checked {
    function checked(self: borrow Self) -> Int64 effects { fails<Problem> }
}

implementation Checked for Int64 {
    function checked(self: borrow Self) -> Int64 effects { fails<Problem> } {
        if self < 0 { fail Problem.bad }
        return self
    }
}

capability Store {
    function load(key: Int64) -> Int64 effects { fails<Problem> } {
        if key < 0 { fail Problem.bad }
        return key
    }
}

function plain(value: Int64) -> Int64 effects { pure } {
    return value
}

function direct(value: Int64) -> Int64 effects { fails<Problem> } {
    return risky(value)
}

function method(value: Int64) -> Int64 effects { fails<Problem> } {
    return value.checked()
}

function through(callback: function(Int64) -> Int64 effects { fails<Problem> }) -> Int64
effects { fails<Problem> }
{
    return callback(1)
}

function operation(store: borrow capability Store) -> Int64 effects { fails<Problem> } {
    return store.load(1)
}

function nested(value: Int64) -> Int64 effects { fails<Problem> } {
    return try risky(plain(risky(value)))
}

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return a
}
