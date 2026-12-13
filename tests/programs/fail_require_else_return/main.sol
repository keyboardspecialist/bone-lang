module programs.fail_require_else_return

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    require a > 0 else { return 0 - 1 }
    require b > 0 else { return 0 - 2 }
    return a / b
}
