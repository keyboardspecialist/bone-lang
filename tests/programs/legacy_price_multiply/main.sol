module programs.legacy_price_multiply
@entry
public function launch(price: Int64, quantity: Int64) -> Int64 effects { pure } { return price * quantity }
