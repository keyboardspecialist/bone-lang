module programs.legacy_requires_unsupported_price
@entry
public function launch(price: Int64, quantity: Int64) -> Int64 effects { pure } requires { quantity + 1 >= 0 } { return price * quantity }
