module dispatch.change_tests

use dispatch.fleet.Kind
use dispatch.fleet.RawVehicle
use dispatch.fleet.Vehicle
use dispatch.geo.Speed
use dispatch.geo.point
use dispatch.loading.first_fit_decreasing
use dispatch.loading.load_of
use dispatch.parcels.Grams
use dispatch.parcels.Liters
use dispatch.parcels.Parcel
use dispatch.parcels.Priority
use dispatch.parcels.parcel_ids
use dispatch.routing.route_ids
use dispatch.schedule.plan_day
use dispatch.time.window

function package(id: Text, x: Int64, grams: Int64) -> Parcel
effects { pure }
requires { grams > 0 && grams <= 40000 && x >= 0 && x <= 500 }
{
    return Parcel { id = id, order = "o1", weight = Grams(grams), volume = Liters(2), priority = Priority.standard, destination = point(x, 100), window = window(480, 900), fragile = false, signature = false }
}

function van(id: Text, kilograms: Int64, start: Int64) -> Vehicle
effects { pure }
requires { kilograms > 0 && kilograms <= 3000 && start >= 0 && start < 1020 }
{
    return Vehicle(RawVehicle { id = id, kind = Kind.van, max_grams = kilograms * 1000, max_liters = 100, speed = Speed(30), cents_per_km = 35, cents_per_hour = 1500, shift = window(start, 1020) })
}

test "loads are listed in the order of the fleet" {
    let fleet = [van("small", 10, 480), van("mid", 15, 480), van("big", 20, 480)]
    let assignment = first_fit_decreasing([package("a", 110, 15000), package("b", 120, 12000), package("c", 130, 9000)], fleet)
    assignment.loads[0].value.vehicle == "small" && assignment.loads[1].value.vehicle == "mid" && assignment.loads[2].value.vehicle == "big" && parcel_ids(assignment.loads[2].value.parcels) == ["a"] && parcel_ids(assignment.loads[1].value.parcels) == ["b"] && parcel_ids(assignment.loads[0].value.parcels) == ["c"]
}

test "the vehicles are still filled largest first" {
    let assignment = first_fit_decreasing([package("a", 110, 4000)], [van("small", 10, 480), van("big", 20, 480)])
    length(assignment.loads[0].value.parcels) == 0 && parcel_ids(assignment.loads[1].value.parcels) == ["a"]
}

test "each route is driven by the vehicle that carries its parcels" {
    let fleet = [van("small", 10, 480), van("big", 20, 480)]
    let plan = plan_day(point(100, 100), fleet, [package("a", 110, 15000), package("c", 130, 9000)])
    var right = length(plan.routes) == 2
    for route in plan.routes {
        match load_of(plan.assignment, route.value.vehicle) {
            some(load) => {
                right = right && parcel_ids(load.value.parcels) == route_ids(route.value.stops)
            }
            none => {
                right = false
            }
        }
    }
    right
}

test "a route keeps to the shift of its own vehicle" {
    let fleet = [van("late", 10, 600), van("early", 20, 480)]
    let plan = plan_day(point(100, 100), fleet, [package("a", 110, 15000)])
    length(plan.routes) == 1 && plan.routes[0].value.vehicle == "early" && plan.routes[0].value.timeline.value.depart == 480
}
