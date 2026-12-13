module programs.legacy_requires_function_value_call
function helper(v: Int64) -> Bool effects { pure } { return v > 0 }
function core(v: Int64) -> Int64 effects { pure } requires { { let f = helper f(v) } } { return v }
@entry
public function launch() -> Int64 effects { pure } { return core(4) }
