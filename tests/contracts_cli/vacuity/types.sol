module vacuity.types

/// Between one and one thousand.
public type Count = refined Int64 where self > 0 && self <= 1000
