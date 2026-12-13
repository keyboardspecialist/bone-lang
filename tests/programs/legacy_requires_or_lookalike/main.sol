module programs.legacy_requires_or_lookalike
@entry
public function launch(subtotal: Int64, loyalty: Int64) -> Int64 effects { pure } requires { if subtotal >= 10000 { true } else { loyalty >= 12 } } { return subtotal }
