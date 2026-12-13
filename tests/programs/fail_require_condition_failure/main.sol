module programs.fail_require_condition_failure

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    require 100 / a > b else { return 0 }
    return 1
}
