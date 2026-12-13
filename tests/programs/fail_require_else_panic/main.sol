module programs.fail_require_else_panic

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { panic } {
    require b != 0 else { panic "divisor must not be zero" }
    return a / b
}
