module programs.legacy_requires_checked_price
@entry
public function launch(price: Int64, quantity: Int64) -> Int64 effects { pure } requires { quantity >= 0 } { return price * quantity }
