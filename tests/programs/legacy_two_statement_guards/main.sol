module programs.legacy_two_statement_guards
@entry
public function launch(total: Int64, units: Int64) -> Int64 effects { pure } { require total > 0 else { unreachable } require units > 0 else { unreachable } return total / units }
