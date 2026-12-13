module programs.legacy_requires_strict_computed
@entry
public function launch(start: Int64, end: Int64) -> Int64 effects { pure } requires { end + 1 > start } { return end - start }
