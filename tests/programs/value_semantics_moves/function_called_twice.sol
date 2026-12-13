module programs.value_semantics_moves.function_called_twice

function double(value: Int64) -> Int64 effects { pure } {
    return value * 2
}

function apply_twice(f: function(Int64) -> Int64 effects { pure }, value: Int64) -> Int64
effects { pure }
{
    return f(f(value))
}

@entry
public function launch(value: Int64) -> Int64 effects { pure } {
    return apply_twice(double, value)
}
