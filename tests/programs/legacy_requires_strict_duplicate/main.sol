module programs.legacy_requires_strict_duplicate
@entry
public function launch(start: Int64, end: Int64) -> Int64 effects { pure } requires { end > end } { return end - start }
