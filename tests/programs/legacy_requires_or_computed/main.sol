module programs.legacy_requires_or_computed
@entry
public function launch(subtotal: Int64, loyalty: Int64) -> Int64 effects { pure } requires { subtotal >= 10000 || loyalty + 1 >= 12 } { return subtotal }
