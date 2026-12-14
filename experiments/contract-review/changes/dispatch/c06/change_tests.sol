module dispatch.change_tests

use dispatch.fleet.Kind
use dispatch.fleet.RawVehicle
use dispatch.fleet.Vehicle
use dispatch.fleet.all_kinds
use dispatch.fleet.can_carry
use dispatch.fleet.kind_named
use dispatch.fleet.takes_fragile
use dispatch.geo.Speed
use dispatch.geo.point
use dispatch.parcels.Grams
use dispatch.parcels.Liters
use dispatch.parcels.Parcel
use dispatch.parcels.Priority
use dispatch.time.window

function rig(kind: Kind) -> Vehicle
effects { pure }
{
    return Vehicle(RawVehicle { id = "r", kind = kind, max_grams = 30000, max_liters = 120, speed = Speed(18), cents_per_km = 0, cents_per_hour = 0, shift = window(480, 900) })
}

function box(grams: Int64, liters: Int64, fragile: Bool) -> Parcel
effects { pure }
requires { grams > 0 && grams <= 40000 && liters > 0 && liters <= 300 }
{
    return Parcel { id = "p", order = "o", weight = Grams(grams), volume = Liters(liters), priority = Priority.standard, destination = point(1, 1), window = window(480, 600), fragile = fragile, signature = false }
}

test "a bike takes a parcel of exactly its limit, by weight or by volume" {
    let bike = rig(Kind.bike)
    can_carry(bike, box(5000, 1, false)) && can_carry(bike, box(100, 25, false)) && !can_carry(bike, box(5001, 1, false)) && !can_carry(bike, box(100, 26, false))
}

test "a bike refuses fragile parcels, vans and trucks only their capacity" {
    let bike = rig(Kind.bike)
    let van = rig(Kind.van)
    let truck = rig(Kind.truck)
    !can_carry(bike, box(100, 1, true)) && can_carry(van, box(100, 1, true)) && can_carry(truck, box(30000, 120, true)) && !can_carry(van, box(30001, 1, false)) && !can_carry(truck, box(100, 121, false))
}

test "kinds, their names and the fragile rule" {
    all_kinds() == [Kind.bike, Kind.van, Kind.truck] && kind_named("bike") == Option.some(Kind.bike) && kind_named("truck") == Option.some(Kind.truck) && kind_named("Van") == Option.none && kind_named("") == Option.none && !takes_fragile(Kind.bike) && takes_fragile(Kind.van)
}
