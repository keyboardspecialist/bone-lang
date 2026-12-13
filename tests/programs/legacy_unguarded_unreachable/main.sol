module programs.legacy_unguarded_unreachable
@entry
public function launch(total: Int64, units: Int64) -> Int64 effects { pure } { unreachable because { true } }
