module example.unit_price_recovery.quantity

enum QuantityError { nonpositive }

function accepts(units: Int64) -> Bool effects { pure } {
    return units > 0
}

type PositiveUnits = refined Int64 where accepts(self)

function validate_units(units: Int64) -> PositiveUnits
effects { fails<QuantityError> }
fails { nonpositive when !accepts(units) }
{
    require accepts(units) else { fail QuantityError.nonpositive }
    return PositiveUnits(units)
}

public function quote(total: Int64, units: Int64) -> Int64 effects { pure } {
    try validate_units(units) recover {
        nonpositive => { return total / 10 }
    }
    return total / units
}

test "positive units are accepted" try validate_units(4) == PositiveUnits(4)
test "zero units are rejected" {
    let units = try validate_units(0) recover {
        nonpositive => PositiveUnits(10)
    }
    units == PositiveUnits(10)
}
test "negative units are rejected" {
    let units = try validate_units(-2) recover {
        nonpositive => PositiveUnits(10)
    }
    units == PositiveUnits(10)
}
