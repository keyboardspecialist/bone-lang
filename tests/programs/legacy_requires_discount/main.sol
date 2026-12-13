module programs.legacy_requires_discount
@entry
public function launch(subtotal: Int64, loyalty: Int64) -> Int64 effects { pure } requires { subtotal >= 10000 || loyalty >= 12 } { return subtotal - subtotal / 10 }
