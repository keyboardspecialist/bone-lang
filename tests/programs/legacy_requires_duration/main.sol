module programs.legacy_requires_duration
@entry
public function launch(start: Int64, end: Int64) -> Int64 effects { pure } requires { end > start } { return end - start }
