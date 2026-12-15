module dispatch.schedule

use dispatch.fleet.Vehicle
use dispatch.fleet.break_deadline
use dispatch.fleet.largest_first
use dispatch.fleet.required_break
use dispatch.fleet.running_cost
use dispatch.geo.Point
use dispatch.geo.drive_minutes
use dispatch.loading.Assignment
use dispatch.loading.first_fit_decreasing
use dispatch.parcels.Parcel
use dispatch.routing.Stop
use dispatch.routing.by_closing_window
use dispatch.routing.cheapest_insertion
use dispatch.routing.improve_by_swaps
use dispatch.routing.nearest_neighbor
use dispatch.routing.stops_for
use dispatch.routing.tour_blocks
use dispatch.time.larger
use dispatch.time.length_of
use dispatch.time.minutes_late

/// What happens at one stop, before it is checked.
public record RawVisit {
    parcel: Text,
    arrival: Int64,
    start: Int64,
    wait: Int64,
    late: Int64,
    departure: Int64,
}

/// What happens at one stop: when the vehicle arrives, when the driver
/// starts handing over the parcel (after waiting for the window to open),
/// how late that is, and when the vehicle leaves.
public type Visit = refined RawVisit where self.arrival >= 0 && self.start >= self.arrival && self.wait == self.start - self.arrival && self.late >= 0 && self.late <= self.start && self.departure >= self.start && self.departure <= 1000000

/// A vehicle's day on one route, before it is checked.
public record RawTimeline {
    depart: Int64,
    visits: List<Visit>,
    back: Int64,
    break_start: Option<Int64>,
    break_minutes: Int64,
}

/// A vehicle's day on one route: when it leaves the depot, what happens
/// at each stop in turn, when it is back, and when the driver takes the
/// break. Each visit begins after the one before has ended.
public type Timeline = refined RawTimeline where self.depart >= 0 && self.depart <= 1440 && self.back >= self.depart && self.back <= 1000000 && self.break_minutes >= 0 && self.break_minutes <= 45 && (all v in self.visits { v.value.arrival >= self.depart && v.value.departure <= self.back }) && (all i in 1 .. length(self.visits) { self.visits[i].value.arrival >= self.visits[i - 1].value.departure })

/// A vehicle's planned route, before it is checked.
public record RawRoute {
    vehicle: Text,
    stops: List<Stop>,
    timeline: Timeline,
    blocks: Int64,
    cost: Int64,
}

/// A vehicle's planned route for the day and what it costs to run: the
/// timeline has a visit for each stop, in the same order.
public type VehicleRoute = refined RawRoute where length(self.stops) == length(self.timeline.value.visits) && (all i in 0 .. length(self.stops) { self.stops[i].parcel == self.timeline.value.visits[i].value.parcel }) && self.blocks >= 0 && self.blocks <= 1000000 && self.cost >= 0 && self.cost <= 1000000000

/// The plan for a day: how the parcels were loaded and each used vehicle's
/// route.
public record DayPlan {
    assignment: Assignment,
    routes: List<VehicleRoute>,
}

/// Why a route cannot be driven as planned.
public enum ScheduleError {
    before_shift(depart: Int64),
    window_missed(parcel: Text, late: Int64),
    shift_overrun(minutes: Int64),
    break_missed(worked: Int64),
}

/// The times of route driven by vehicle from depot, leaving at depart.
/// The vehicle waits at a stop until its window opens. The driver's break
/// is taken during the first wait at least as long as the break, or else
/// just before the leg that would carry the driver past the break
/// deadline of the shift, or not at all when the route ends before it.
public function timeline(depot: Point, vehicle: Vehicle, route: List<Stop>, depart: Int64) -> Timeline
effects { pure }
requires { depart >= 0 && depart <= 1440 }
ensures {
    length(result.value.visits) == length(route)
    all i in 0 .. length(route) { result.value.visits[i].value.parcel == route[i].parcel }
    result.value.depart == depart
}
{
    let spec = vehicle.value
    let pause = required_break(length_of(spec.shift))
    let deadline = spec.shift.value.start + break_deadline()
    var break_start: Option<Int64> = Option.none
    var visits: List<Visit> = []
    var clock = depart
    var here = depot
    for stop in route {
        let drive = drive_minutes(here, stop.place, spec.speed)
        if pause > 0 && break_start == Option.none && clock + drive > deadline {
            break_start = Option.some(clock)
            clock += pause
        }
        let arrival = clock + drive
        var start = larger(arrival, stop.window.value.start)
        if pause > 0 && break_start == Option.none && start - arrival >= pause {
            break_start = Option.some(arrival)
        }
        let late = minutes_late(stop.window, start)
        let departure = start + stop.service.value
        visits += [Visit(RawVisit { parcel = stop.parcel, arrival = arrival, start = start, wait = start - arrival, late = late, departure = departure })]
        clock = departure
        here = stop.place
    }
    let home = drive_minutes(here, depot, spec.speed)
    if pause > 0 && break_start == Option.none && clock + home > deadline {
        break_start = Option.some(clock)
        clock += pause
    }
    return Timeline(RawTimeline { depart = depart, visits = visits, back = clock + home, break_start = break_start, break_minutes = pause })
}

/// The minutes past their windows over all visits.
public function total_late(plan: Timeline) -> Int64
effects { pure }
ensures { result == sum v in plan.value.visits { v.value.late } }
{
    return sum v in plan.value.visits { v.value.late }
}

/// The minutes spent waiting for windows to open over all visits.
public function total_wait(plan: Timeline) -> Int64
effects { pure }
ensures { result >= 0 }
{
    return sum v in plan.value.visits { v.value.wait }
}

/// The number of visits that start inside their window.
public function on_time_count(plan: Timeline) -> Int64
effects { pure }
ensures { result >= 0 && result <= length(plan.value.visits) }
{
    return count v in plan.value.visits { v.value.late == 0 }
}

/// The minutes from leaving the depot to being back.
public function route_minutes(plan: Timeline) -> Int64
effects { pure }
ensures { result == plan.value.back - plan.value.depart }
{
    return plan.value.back - plan.value.depart
}

/// Whether plan fits vehicle's shift: it leaves no earlier than the shift
/// starts, a break the shift needs is taken by the deadline when the route
/// runs past it, and the vehicle is back, with any break still owed, by
/// the end of the shift.
public function fits_shift(plan: Timeline, vehicle: Vehicle) -> Bool
effects { pure }
{
    let shift = vehicle.value.shift.value
    if plan.value.depart < shift.start {
        return false
    }
    let deadline = shift.start + break_deadline()
    let finish = match plan.value.break_start {
        some(at) => {
            if at > deadline {
                return false
            }
            plan.value.back
        }
        none => {
            if plan.value.break_minutes > 0 && plan.value.back > deadline {
                return false
            }
            plan.value.back + plan.value.break_minutes
        }
    }
    return finish <= shift.end
}

/// The times of route as timeline gives them, or the first reason the
/// route cannot be driven: leaving before the shift, a visit that misses
/// its window, a missed break, or overrunning the shift.
public function check_route(depot: Point, vehicle: Vehicle, route: List<Stop>, depart: Int64) -> Timeline
effects { fails<ScheduleError> }
requires { depart >= 0 && depart <= 1440 }
ensures {
    result == timeline(depot, vehicle, route, depart)
    total_late(result) == 0
    fits_shift(result, vehicle)
}
fails {
    ScheduleError.before_shift(depart) when depart < vehicle.value.shift.value.start
    window_missed(_, _)
    break_missed(_)
    shift_overrun(_)
}
{
    let plan = timeline(depot, vehicle, route, depart)
    for visit in plan.value.visits {
        if visit.value.late > 0 {
            fail ScheduleError.window_missed(visit.value.parcel, visit.value.late)
        }
    }
    let shift = vehicle.value.shift.value
    let deadline = shift.start + break_deadline()
    let owed = match plan.value.break_start {
        some(at) => {
            if at > deadline {
                fail ScheduleError.break_missed(at - shift.start)
            }
            0
        }
        none => {
            if plan.value.break_minutes > 0 && plan.value.back > deadline {
                fail ScheduleError.break_missed(plan.value.back - shift.start)
            }
            plan.value.break_minutes
        }
    }
    if plan.value.back + owed > shift.end {
        fail ScheduleError.shift_overrun(plan.value.back + owed - shift.end)
    }
    return plan
}

/// The latest minute vehicle can leave depot and still reach every stop
/// of route inside its window, searched between the start of the shift
/// and 30 minutes before its end; none when even leaving at the start of
/// the shift some stop is late.
public function latest_departure(depot: Point, vehicle: Vehicle, route: List<Stop>) -> Option<Int64>
effects { pure }
ensures {
    match result {
        some(at) => at >= vehicle.value.shift.value.start && total_late(timeline(depot, vehicle, route, at)) == 0
        none => total_late(timeline(depot, vehicle, route, vehicle.value.shift.value.start)) > 0
    }
}
{
    let shift = vehicle.value.shift.value
    var low = shift.start
    if total_late(timeline(depot, vehicle, route, low)) > 0 {
        return Option.none
    }
    var high = larger(low, shift.end - 30)
    if total_late(timeline(depot, vehicle, route, high)) == 0 {
        return Option.some(high)
    }
    while high - low > 1 decreases { high - low } {
        let middle = low + (high - low) / 2
        if total_late(timeline(depot, vehicle, route, middle)) == 0 {
            low = middle
        } else {
            high = middle
        }
    }
    return Option.some(low)
}

/// The minute a vehicle leaves for route: the start of its shift, or later
/// when the first window opens later than the vehicle would arrive, so
/// that it does not wait at the first stop.
public function departure_for(depot: Point, vehicle: Vehicle, route: List<Stop>) -> Int64
effects { pure }
ensures { result >= vehicle.value.shift.value.start }
{
    let start = vehicle.value.shift.value.start
    if length(route) == 0 {
        return start
    }
    let first = route[0]
    let drive = drive_minutes(depot, first.place, vehicle.value.speed)
    return larger(start, first.window.value.start - drive)
}

/// Whether a candidate route with the given lateness and length is better
/// than the best so far: less late first, then shorter.
function better_route(late: Int64, blocks: Int64, best_late: Int64, best_blocks: Int64) -> Bool
effects { pure }
{
    if late != best_late {
        return late < best_late
    }
    return blocks < best_blocks
}

/// The route for vehicle through parcels, with its timeline, tour length
/// and running cost. Three orders are tried: cheapest insertion and
/// nearest neighbor, each improved by swapping stops, and the stops by
/// closing window. The one with the fewest minutes late wins, then the
/// shortest, then the earlier tried. The vehicle leaves at the minute
/// departure_for gives.
public function plan_route(depot: Point, vehicle: Vehicle, parcels: List<Parcel>) -> VehicleRoute
effects { pure }
ensures {
    result.value.vehicle == vehicle.value.id
    length(result.value.stops) == length(parcels)
}
{
    let stops = stops_for(parcels)
    let candidates = [improve_by_swaps(depot, cheapest_insertion(depot, stops)), improve_by_swaps(depot, nearest_neighbor(depot, stops)), by_closing_window(stops)]
    var best = candidates[0]
    var best_plan = timeline(depot, vehicle, best, departure_for(depot, vehicle, best))
    var best_blocks = tour_blocks(depot, best)
    for index in 1 .. length(candidates) {
        let route = candidates[index]
        let plan = timeline(depot, vehicle, route, departure_for(depot, vehicle, route))
        let blocks = tour_blocks(depot, route)
        if better_route(total_late(plan), blocks, total_late(best_plan), best_blocks) {
            best = route
            best_plan = plan
            best_blocks = blocks
        }
    }
    let cost = running_cost(vehicle, best_blocks, best_plan.value.back - best_plan.value.depart)
    return VehicleRoute(RawRoute { vehicle = vehicle.value.id, stops = best, timeline = best_plan, blocks = best_blocks, cost = cost })
}

/// Plans the day: loads parcels onto the fleet by first-fit decreasing and
/// plans a route for every vehicle that carries something, in the order
/// the vehicles were filled.
public function plan_day(depot: Point, fleet: List<Vehicle>, parcels: List<Parcel>) -> DayPlan
effects { pure }
ensures { length(result.routes) <= length(fleet) }
{
    let assignment = first_fit_decreasing(parcels, fleet)
    let vehicles = largest_first(fleet)
    var routes: List<VehicleRoute> = []
    for index in 0 .. length(assignment.loads) {
        let load = assignment.loads[index]
        if length(load.value.parcels) > 0 {
            routes += [plan_route(depot, vehicles[index], load.value.parcels)]
        }
    }
    return DayPlan { assignment = assignment, routes = routes }
}

/// The routes of plan whose timeline does not fit their vehicle's shift or
/// misses a window, by vehicle id.
public function troubled_routes(plan: DayPlan, fleet: List<Vehicle>) -> List<Text>
effects { pure }
{
    var troubled: List<Text> = []
    for route in plan.routes {
        for vehicle in fleet {
            if vehicle.value.id == route.value.vehicle {
                if !fits_shift(route.value.timeline, vehicle) || total_late(route.value.timeline) > 0 {
                    troubled += [route.value.vehicle]
                }
            }
        }
    }
    return troubled
}

/// The total running cost of the day in cents.
public function day_cost(plan: DayPlan) -> Int64
effects { pure }
ensures { result >= 0 }
{
    var total = 0
    for route in plan.routes {
        total += route.value.cost
    }
    return total
}
