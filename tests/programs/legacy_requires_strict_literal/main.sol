module programs.legacy_requires_strict_literal
@entry
public function launch(start: Int64, end: Int64) -> Int64 effects { pure } requires { end > 5 } { return end - start }
