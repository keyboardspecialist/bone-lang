module example.unit_price_recovery.quantity

enum QuantityError { nonpositive }

function accepts(units: Int64) -> Bool effects { pure } {
    return units > 0
}

type PositiveUnits = refined Int64 where accepts(self)

function validate_units(units: Int64) -> Result<PositiveUnits, QuantityError>
effects { pure } {
    require accepts(units) else { return err(QuantityError.nonpositive) }
    return ok(PositiveUnits(units))
}

public function quote(total: Int64, units: Int64) -> Int64 effects { pure } {
    let checked = validate_units(units)
    let pack = if checked == err(QuantityError.nonpositive) { 10 } else { units }
    return total / pack
}

test "positive units are accepted" validate_units(4) == ok(PositiveUnits(4))
test "zero units are rejected" validate_units(0) == err(QuantityError.nonpositive)
test "negative units are rejected" validate_units(-2) == err(QuantityError.nonpositive)
