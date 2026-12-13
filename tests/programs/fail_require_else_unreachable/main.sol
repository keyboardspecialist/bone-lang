module programs.fail_require_else_unreachable

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    require a >= 0 else { unreachable because { a >= 0 } }
    return a + b
}
