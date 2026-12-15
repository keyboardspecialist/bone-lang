module dispatch.fleet

use dispatch.geo.Speed
use dispatch.geo.billable_kilometers
use dispatch.parcels.Parcel
use dispatch.parcels.chargeable_grams
use dispatch.time.Window
use dispatch.time.ceil_div
use dispatch.time.length_of

/// The kinds of vehicle the courier runs.
public enum Kind {
    bike,
    van,
    truck,
}

/// A vehicle as it is described, before it is checked.
public record RawVehicle {
    id: Text,
    kind: Kind,
    max_grams: Int64,
    max_liters: Int64,
    speed: Speed,
    cents_per_km: Int64,
    cents_per_hour: Int64,
    shift: Window,
}

/// A vehicle of the fleet: it carries something, carries no more than a
/// truck can, and costs nothing negative to run. Built with `try`, a
/// description that is not a vehicle fails with `invalid_vehicle`.
public type Vehicle = refined RawVehicle where self.max_grams > 0 && self.max_grams <= 3000000 && self.max_liters > 0 && self.max_liters <= 20000 && self.cents_per_km >= 0 && self.cents_per_km <= 1000 && self.cents_per_hour >= 0 && self.cents_per_hour <= 10000 fails FleetError.invalid_vehicle(self.id)

/// Why a vehicle cannot be found or a fleet is not acceptable.
public enum FleetError {
    unknown_vehicle(id: Text),
    duplicate_vehicle(id: Text),
    empty_fleet,
    invalid_vehicle(id: Text),
}

/// The heaviest parcel a bike may carry, in grams.
public function bike_parcel_limit() -> Int64
effects { pure }
ensures { result > 0 }
{
    return 5000
}

/// Whether vehicle may carry parcel at all, ignoring what it already
/// carries: the parcel must fit the empty vehicle, and a bike takes no
/// fragile parcel and none above its parcel limit.
public function can_carry(vehicle: Vehicle, parcel: Parcel) -> Bool
effects { pure }
{
    let spec = vehicle.value
    if parcel.weight.value > spec.max_grams || parcel.volume.value > spec.max_liters {
        return false
    }
    if spec.kind == Kind.bike {
        return !parcel.fragile && chargeable_grams(parcel) <= bike_parcel_limit()
    }
    return true
}

/// The name of a kind as it is written in commands and reports.
public function kind_name(kind: Kind) -> Text
effects { pure }
{
    return match kind {
        bike => "bike"
        van => "van"
        truck => "truck"
    }
}

/// The kind with the given name, or none.
public function kind_named(name: Text) -> Option<Kind>
effects { pure }
{
    if name == "bike" {
        return Option.some(Kind.bike)
    }
    if name == "van" {
        return Option.some(Kind.van)
    }
    if name == "truck" {
        return Option.some(Kind.truck)
    }
    return Option.none
}

/// The break a driver must take in a shift of shift_minutes: none up to six
/// hours, 30 minutes up to nine hours, 45 minutes beyond.
public function required_break(shift_minutes: Int64) -> Int64
effects { pure }
requires { shift_minutes >= 0 }
ensures {
    result == 0 || result == 30 || result == 45
    shift_minutes <= 360 || result > 0
}
{
    if shift_minutes <= 360 {
        return 0
    }
    if shift_minutes <= 540 {
        return 30
    }
    return 45
}

/// The latest number of minutes into a shift by which the break must have
/// started.
public function break_deadline() -> Int64
effects { pure }
{
    return 300
}

/// The minutes vehicle's driver can work in a shift: its length less the
/// required break.
public function working_minutes(vehicle: Vehicle) -> Int64
effects { pure }
ensures { result == length_of(vehicle.value.shift) - required_break(length_of(vehicle.value.shift)) }
{
    let shift = length_of(vehicle.value.shift)
    return shift - required_break(shift)
}

/// The cost in cents of running vehicle over blocks of road for minutes of
/// driver time: every started kilometer at the kilometer rate, and the
/// hourly rate for the minutes, rounded up to a whole cent.
public function running_cost(vehicle: Vehicle, blocks: Int64, minutes: Int64) -> Int64
effects { pure }
requires { blocks >= 0 && blocks <= 1000000 && minutes >= 0 && minutes <= 1000000 }
ensures { result >= 0 }
{
    let spec = vehicle.value
    let distance_cost = billable_kilometers(blocks) * spec.cents_per_km
    let time_cost = ceil_div(minutes * spec.cents_per_hour, 60)
    return distance_cost + time_cost
}

/// The vehicle with id.
public function find_vehicle(fleet: List<Vehicle>, id: Text) -> Vehicle
effects { fails<FleetError> }
ensures { result.value.id == id }
fails { FleetError.unknown_vehicle(id) when all v in fleet { v.value.id != id } }
{
    for vehicle in fleet {
        if vehicle.value.id == id {
            return vehicle
        }
    }
    fail FleetError.unknown_vehicle(id)
}

/// Checks that the fleet has a vehicle and no two vehicles share an id.
public function validate_fleet(fleet: List<Vehicle>) -> ()
effects { fails<FleetError> }
fails {
    FleetError.empty_fleet when length(fleet) == 0
    duplicate_vehicle(_)
}
{
    var seen: List<Text> = []
    for vehicle in fleet {
        if any id in seen { id == vehicle.value.id } {
            fail FleetError.duplicate_vehicle(vehicle.value.id)
        }
        seen += [vehicle.value.id]
    }
}

/// Whether first should be filled before second: the one that carries
/// more weight, then more volume, then the cheaper per kilometer, then the
/// smaller id.
function fill_before(first: Vehicle, second: Vehicle) -> Bool
effects { pure }
{
    let a = first.value
    let b = second.value
    if a.max_grams != b.max_grams {
        return a.max_grams > b.max_grams
    }
    if a.max_liters != b.max_liters {
        return a.max_liters > b.max_liters
    }
    if a.cents_per_km != b.cents_per_km {
        return a.cents_per_km < b.cents_per_km
    }
    return a.id < b.id
}

/// The fleet in the order it is filled: largest weight capacity first.
public function largest_first(fleet: List<Vehicle>) -> List<Vehicle>
effects { pure }
ensures {
    length(result) == length(fleet)
    all i in 1 .. length(result) { result[i - 1].value.max_grams >= result[i].value.max_grams }
}
{
    var sorted: List<Vehicle> = []
    for vehicle in fleet {
        var placed: List<Vehicle> = []
        var inserted = false
        for other in sorted {
            if !inserted && fill_before(vehicle, other) {
                placed += [vehicle]
                inserted = true
            }
            placed += [other]
        }
        if !inserted {
            placed += [vehicle]
        }
        sorted = placed
    }
    return sorted
}
