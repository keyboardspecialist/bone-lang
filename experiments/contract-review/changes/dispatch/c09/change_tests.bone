module dispatch.change_tests

use dispatch.fleet.Kind
use dispatch.fleet.RawVehicle
use dispatch.fleet.Vehicle
use dispatch.geo.Speed
use dispatch.geo.point
use dispatch.parcels.Grams
use dispatch.parcels.Liters
use dispatch.parcels.Parcel
use dispatch.parcels.Priority
use dispatch.routing.stops_for
use dispatch.schedule.departure_for
use dispatch.schedule.fits_shift
use dispatch.schedule.plan_day
use dispatch.schedule.timeline
use dispatch.schedule.total_late
use dispatch.schedule.troubled_routes
use dispatch.time.window

function item(id: Text, x: Int64, from: Int64, to: Int64) -> Parcel
effects { pure }
requires { from >= 0 && from < to && to <= 1440 && x >= 0 && x <= 500 }
{
    return Parcel { id = id, order = "o1", weight = Grams(1000), volume = Liters(2), priority = Priority.standard, destination = point(x, 100), window = window(from, to), fragile = false, signature = false }
}

function rig(start: Int64, end: Int64) -> Vehicle
effects { pure }
requires { start >= 0 && start < end && end <= 1440 }
{
    return Vehicle(RawVehicle { id = "v1", kind = Kind.van, max_grams = 800000, max_liters = 3000, speed = Speed(30), cents_per_km = 35, cents_per_hour = 1500, shift = window(start, end) })
}

test "a first window after the break deadline: arrive by the deadline and take the break while waiting" {
    let van = rig(480, 1020)
    let depot = point(100, 100)
    let late_window = stops_for([item("a", 130, 900, 1000)])
    let near_deadline = stops_for([item("a", 130, 800, 900)])
    let leave = departure_for(depot, van, late_window)
    let plan = timeline(depot, van, late_window, leave)
    let near = departure_for(depot, van, near_deadline)
    let near_plan = timeline(depot, van, near_deadline, near)
    leave == 774 && plan.value.break_start == Option.some(780) && plan.value.visits[0].value.start == 900 && fits_shift(plan, van) && total_late(plan) == 0 && near == 764 && near_plan.value.break_start == Option.some(770) && fits_shift(near_plan, van)
}

test "a planned day with a late first window fits the shift" {
    let van = rig(480, 1020)
    let plan = plan_day(point(100, 100), [van], [item("a", 130, 900, 1000)])
    plan.routes[0].value.timeline.value.depart == 774 && troubled_routes(plan, [van]) == []
}

test "departures that already left time for the break are unchanged" {
    let van = rig(480, 1020)
    let depot = point(100, 100)
    let none: List<Parcel> = []
    departure_for(depot, van, stops_for([item("a", 130, 600, 700)])) == 594 && departure_for(depot, van, stops_for([item("a", 130, 786, 900)])) == 780 && departure_for(depot, van, stops_for([item("a", 130, 783, 900)])) == 777 && departure_for(depot, van, stops_for(none)) == 480 && departure_for(depot, van, stops_for([item("a", 130, 400, 900)])) == 480
}

test "a shift that needs no break leaves just in time, however late" {
    let short = rig(480, 840)
    departure_for(point(100, 100), short, stops_for([item("a", 130, 900, 1000)])) == 894
}
