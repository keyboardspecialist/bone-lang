module dispatch.tests

use dispatch.cli.InputError
use dispatch.cli.Request
use dispatch.cli.parse_request
use dispatch.fleet.FleetError
use dispatch.fleet.Kind
use dispatch.fleet.RawVehicle
use dispatch.fleet.Vehicle
use dispatch.fleet.can_carry
use dispatch.fleet.required_break
use dispatch.fleet.running_cost
use dispatch.geo.Point
use dispatch.geo.Speed
use dispatch.geo.Zone
use dispatch.geo.distance
use dispatch.geo.point
use dispatch.geo.travel_minutes
use dispatch.geo.zone_of
use dispatch.loading.LoadError
use dispatch.loading.add_parcel
use dispatch.loading.empty_load
use dispatch.loading.first_fit_decreasing
use dispatch.loading.load_order
use dispatch.parcels.Grams
use dispatch.parcels.Liters
use dispatch.parcels.Order
use dispatch.parcels.Parcel
use dispatch.parcels.ParcelError
use dispatch.parcels.Priority
use dispatch.parcels.by_urgency
use dispatch.parcels.chargeable_grams
use dispatch.parcels.parcel_ids
use dispatch.parcels.validate_orders
use dispatch.pricing.Quote
use dispatch.pricing.RawQuote
use dispatch.pricing.apply_credit
use dispatch.pricing.format_money
use dispatch.pricing.quote
use dispatch.pricing.round_to_nickel
use dispatch.pricing.standard_tariff
use dispatch.pricing.weight_charge
use dispatch.reports.manifest
use dispatch.reports.pad_right
use dispatch.routing.cheapest_insertion
use dispatch.routing.improve_by_swaps
use dispatch.routing.nearest_neighbor
use dispatch.routing.route_ids
use dispatch.routing.stops_for
use dispatch.routing.tour_blocks
use dispatch.schedule.ScheduleError
use dispatch.schedule.Timeline
use dispatch.schedule.check_route
use dispatch.schedule.latest_departure
use dispatch.schedule.plan_day
use dispatch.schedule.timeline
use dispatch.time.Minute
use dispatch.time.TimeError
use dispatch.time.Window
use dispatch.time.checked_window
use dispatch.time.format_clock
use dispatch.time.intersection
use dispatch.time.free_windows
use dispatch.time.merge_windows
use dispatch.time.minutes_late
use dispatch.time.overlaps
use dispatch.time.parse_clock
use dispatch.time.window
use dispatch.tracking.Status
use dispatch.tracking.TrackingError
use dispatch.tracking.advance
use dispatch.tracking.current_status
use dispatch.tracking.empty_history
use dispatch.tracking.register
use dispatch.tracking.status_counts

function parcel(id: Text, x: Int64, y: Int64, grams: Int64, priority: Priority, from: Int64, to: Int64) -> Parcel
effects { pure }
requires { grams > 0 && grams <= 40000 && from >= 0 && from < to && to <= 1440 && x >= 0 && x <= 500 && y >= 0 && y <= 500 }
{
    return Parcel { id = id, order = "o1", weight = Grams(grams), volume = Liters(2), priority = priority, destination = point(x, y), window = window(from, to), fragile = false, signature = false }
}

function vehicle(id: Text, kind: Kind, kilograms: Int64, liters: Int64) -> Vehicle
effects { pure }
requires { kilograms > 0 && kilograms <= 3000 && liters > 0 && liters <= 20000 }
{
    return Vehicle(RawVehicle { id = id, kind = kind, max_grams = kilograms * 1000, max_liters = liters, speed = Speed(30), cents_per_km = 35, cents_per_hour = 1500, shift = window(480, 1020) })
}

function depot() -> Point
effects { pure }
{
    return point(100, 100)
}

test "windows that only touch do not overlap" {
    let morning = window(480, 600)
    let late_morning = window(600, 720)
    !overlaps(morning, late_morning) && intersection(morning, late_morning) == Option.none && intersection(morning, window(540, 700)) == Option.some(window(540, 600))
}

test "overlapping and touching windows merge" {
    let merged = merge_windows([window(600, 660), window(480, 540), window(540, 570), window(650, 700)])
    merged == [window(480, 570), window(600, 700)]
}

test "clock times parse and print" {
    let nine_thirty = try parse_clock("930")
    let midnight = try parse_clock("2400")
    nine_thirty == 570 && midnight == 1440 && format_clock(545) == "09:05"
}

test "a clock time with too many minutes is out of range" {
    try parse_clock("1275") recover {
        minute: Int64 => false
        out_of_range(text) => text == "1275"
        TimeError => false
    }
}

test "a window that ends before it starts is refused" {
    try checked_window(600, 600) recover {
        w: Window => false
        inverted(start, end) => start == 600 && end == 600
        TimeError => false
    }
}

test "arriving at the end of a window is one minute late" {
    let w = window(540, 600)
    minutes_late(w, 599) == 0 && minutes_late(w, 600) == 1 && minutes_late(w, 615) == 16
}

test "distance is driven along the grid" {
    distance(point(10, 20), point(13, 16)) == 7 && distance(point(13, 16), point(10, 20)) == 7
}

test "a place on a zone limit belongs to the nearer zone" {
    zone_of(depot(), point(130, 100)) == Zone.central && zone_of(depot(), point(131, 100)) == Zone.inner && zone_of(depot(), point(400, 100)) == Zone.remote
}

test "travel time is rounded up to whole minutes" {
    travel_minutes(10, Speed(30)) == 2 && travel_minutes(11, Speed(30)) == 3 && travel_minutes(0, Speed(30)) == 0
}

test "a bulky parcel is charged by volume" {
    var light = parcel("a", 0, 0, 500, Priority.standard, 480, 600)
    light.volume = Liters(10)
    chargeable_grams(light) == 2000
}

test "urgent parcels come first, then the earlier closing window" {
    let parcels = [parcel("a", 0, 0, 100, Priority.standard, 480, 600), parcel("b", 0, 0, 100, Priority.express, 480, 900), parcel("c", 0, 0, 100, Priority.express, 480, 700)]
    parcel_ids(by_urgency(parcels)) == ["c", "b", "a"]
}

test "a parcel id used twice is refused" {
    let first = Order { id = "o1", customer = "acme", parcels = [parcel("p1", 0, 0, 100, Priority.standard, 480, 600)] }
    let second = Order { id = "o2", customer = "bolt", parcels = [parcel("p1", 0, 0, 100, Priority.standard, 480, 600)] }
    try validate_orders([first, second], 420) recover {
        () => false
        duplicate_parcel(id) => id == "p1"
        ParcelError => false
    }
}

test "a same-day parcel needs two hours' notice" {
    let order = Order { id = "o1", customer = "acme", parcels = [parcel("p1", 0, 0, 100, Priority.same_day, 500, 900)] }
    let refused = try validate_orders([order], 420) recover {
        () => false
        too_late_for_same_day(id) => id == "p1"
        ParcelError => false
    }
    let accepted = try validate_orders([order], 380) recover {
        () => true
        ParcelError => false
    }
    refused && accepted
}

test "a parcel moves through its life" {
    var history = empty_history()
    try register(history, "p1", Minute(420))
    try advance(history, "p1", Status.loaded, Minute(470), "v1")
    try advance(history, "p1", Status.out_for_delivery, Minute(480), "")
    try advance(history, "p1", Status.delivered, Minute(530), "front door")
    try current_status(history, "p1") == Status.delivered
}

test "a delivered parcel cannot be loaded again" {
    var history = empty_history()
    try register(history, "p1", Minute(420))
    try advance(history, "p1", Status.loaded, Minute(470), "")
    try advance(history, "p1", Status.out_for_delivery, Minute(480), "")
    try advance(history, "p1", Status.delivered, Minute(530), "")
    try advance(history, "p1", Status.loaded, Minute(540), "") recover {
        () => false
        illegal_transition(id, from, to) => id == "p1" && from == Status.delivered && to == Status.loaded
        TrackingError => false
    }
}

test "a break is owed from six hours of shift" {
    required_break(360) == 0 && required_break(361) == 30 && required_break(540) == 30 && required_break(541) == 45
}

test "running cost counts started kilometers and minutes" {
    let van = vehicle("v1", Kind.van, 800, 3000)
    running_cost(van, 21, 90) == 3 * 35 + 2250
}

test "a bike takes no fragile parcel" {
    var glass = parcel("g", 0, 0, 1000, Priority.standard, 480, 600)
    let bike = vehicle("b1", Kind.bike, 20, 100)
    let plain = can_carry(bike, glass)
    glass.fragile = true
    plain && !can_carry(bike, glass)
}

test "an invalid vehicle fails when built with try" {
    let raw = RawVehicle { id = "x", kind = Kind.van, max_grams = 0, max_liters = 10, speed = Speed(30), cents_per_km = 0, cents_per_hour = 0, shift = window(480, 1020) }
    try Vehicle(raw) recover {
        v: Vehicle => false
        invalid_vehicle(id) => id == "x"
        FleetError => false
    }
}

test "a parcel heavier than what is left is refused" {
    let small = vehicle("s1", Kind.van, 10, 100)
    var load = empty_load(small)
    try add_parcel(load, small, parcel("a", 0, 0, 7000, Priority.standard, 480, 600))
    try add_parcel(load, small, parcel("b", 0, 0, 4000, Priority.standard, 480, 600)) recover {
        () => false
        over_weight(id, excess) => id == "s1" && excess == 1000 && load.value.grams == 7000
        LoadError => false
    }
}

test "first fit decreasing fills the larger vehicle first" {
    let fleet = [vehicle("small", Kind.van, 10, 100), vehicle("big", Kind.van, 20, 100)]
    let parcels = [parcel("a", 0, 0, 6000, Priority.standard, 480, 600), parcel("b", 0, 0, 15000, Priority.standard, 480, 600), parcel("c", 0, 0, 9000, Priority.standard, 480, 600)]
    let assignment = first_fit_decreasing(parcels, fleet)
    parcel_ids(assignment.loads[0].value.parcels) == ["b"] && parcel_ids(assignment.loads[1].value.parcels) == ["c"] && parcel_ids(assignment.unassigned) == ["a"]
}

test "parcels are loaded in reverse delivery order" {
    let parcels = [parcel("a", 0, 0, 100, Priority.standard, 480, 600), parcel("b", 0, 0, 100, Priority.standard, 480, 600), parcel("c", 0, 0, 100, Priority.standard, 480, 600)]
    parcel_ids(load_order(parcels)) == ["c", "b", "a"]
}

test "nearest neighbor drives to the closest stop next" {
    let parcels = [parcel("far", 150, 100, 100, Priority.standard, 480, 900), parcel("near", 105, 100, 100, Priority.standard, 480, 900), parcel("mid", 120, 100, 100, Priority.standard, 480, 900)]
    route_ids(nearest_neighbor(depot(), stops_for(parcels))) == ["near", "mid", "far"]
}

test "the tour returns to the depot" {
    let parcels = [parcel("a", 110, 100, 100, Priority.standard, 480, 900), parcel("b", 110, 110, 100, Priority.standard, 480, 900)]
    tour_blocks(depot(), stops_for(parcels)) == 10 + 10 + 20
}

test "cheapest insertion starts with the farthest stop" {
    let parcels = [parcel("a", 110, 100, 100, Priority.standard, 480, 900), parcel("b", 140, 100, 100, Priority.standard, 480, 900), parcel("c", 120, 100, 100, Priority.standard, 480, 900)]
    let route = cheapest_insertion(depot(), stops_for(parcels))
    tour_blocks(depot(), route) == 80 && length(route) == 3
}

test "swapping stops never makes a tour longer" {
    let parcels = [parcel("a", 140, 100, 100, Priority.standard, 480, 900), parcel("b", 110, 100, 100, Priority.standard, 480, 900), parcel("c", 130, 100, 100, Priority.standard, 480, 900)]
    let stops = stops_for(parcels)
    let improved = improve_by_swaps(depot(), stops)
    tour_blocks(depot(), improved) == 80 && tour_blocks(depot(), stops) == 120
}

test "a vehicle waits for a window to open" {
    let van = vehicle("v1", Kind.van, 800, 3000)
    let stops = stops_for([parcel("a", 130, 100, 100, Priority.standard, 540, 600)])
    let plan = timeline(depot(), van, stops, 480)
    plan.value.visits[0].value.arrival == 486 && plan.value.visits[0].value.start == 540 && plan.value.visits[0].value.wait == 54 && plan.value.visits[0].value.late == 0 && plan.value.back == 548
}

test "a missed window is reported with its lateness" {
    let van = vehicle("v1", Kind.van, 800, 3000)
    let stops = stops_for([parcel("a", 130, 100, 100, Priority.standard, 480, 485)])
    try check_route(depot(), van, stops, 480) recover {
        t: Timeline => false
        window_missed(id, late) => id == "a" && late == 2
        ScheduleError => false
    }
}

test "the day plan loads and routes every parcel that fits" {
    let fleet = [vehicle("v1", Kind.van, 800, 3000)]
    let parcels = [parcel("a", 120, 100, 1000, Priority.standard, 480, 900), parcel("b", 100, 130, 2000, Priority.express, 480, 900)]
    let plan = plan_day(depot(), fleet, parcels)
    length(plan.routes) == 1 && length(plan.routes[0].value.stops) == 2 && plan.routes[0].value.blocks == 100
}

test "weight is charged in tiers" {
    weight_charge(2000) == 0 && weight_charge(2001) == 150 && weight_charge(10000) == 350 && weight_charge(10001) == 410 && weight_charge(12500) == 530
}

test "amounts round to the nearest five cents" {
    round_to_nickel(1232) == 1230 && round_to_nickel(1233) == 1235 && round_to_nickel(1235) == 1235
}

test "a quote adds fees, takes the discount and adds fuel" {
    let order = Order { id = "o1", customer = "acme", parcels = [parcel("a", 110, 100, 1000, Priority.standard, 480, 900), parcel("b", 110, 100, 1000, Priority.standard, 480, 900)] }
    let price = try quote(standard_tariff(), depot(), order)
    price.value.subtotal == 900 && price.value.discount == 45 && price.value.fuel == 68 && price.value.total == 925
}

test "money prints with two decimals" {
    format_money(1205) == "12.05" && format_money(7) == "0.07" && format_money(-250) == "-2.50"
}

test "a manifest has a line per stop and four more" {
    let van = vehicle("v1", Kind.van, 800, 3000)
    let parcels = [parcel("a", 120, 100, 1000, Priority.standard, 480, 900), parcel("b", 100, 130, 2000, Priority.express, 480, 900)]
    let plan = plan_day(depot(), [van], parcels)
    let lines = manifest(van, plan.routes[0], parcels)
    length(lines) == 6 && lines[0] == "manifest v1 (van)" && pad_right("ab", 4) == "ab  "
}

test "a request is read from words" {
    let words = ["depot", "100", "100", "vehicle", "v1", "van", "800", "3000", "30", "800", "1700", "35", "1500", "order", "o1", "acme", "parcel", "p1", "110", "100", "1000", "2", "express", "900", "1200", "fragile", "show", "quotes"]
    let request = try parse_request(words)
    length(request.fleet) == 1 && length(request.orders[0].parcels) == 1 && request.orders[0].parcels[0].fragile && request.shows == ["quotes"]
}

test "a parcel before any order is refused" {
    try parse_request(["depot", "1", "1", "parcel", "p1"]) recover {
        r: Request => false
        parcel_without_order(position) => position == 4
        InputError => false
    }
}

test "free time is what the busy windows leave" {
    free_windows(window(480, 1020), [window(600, 660), window(450, 500), window(650, 720)]) == [window(500, 600), window(720, 1020)]
}

test "a parcel goes out at most three times" {
    var history = empty_history()
    try register(history, "p1", Minute(420))
    try advance(history, "p1", Status.loaded, Minute(470), "")
    try advance(history, "p1", Status.out_for_delivery, Minute(480), "")
    try advance(history, "p1", Status.failed, Minute(500), "")
    try advance(history, "p1", Status.out_for_delivery, Minute(510), "")
    try advance(history, "p1", Status.failed, Minute(520), "")
    try advance(history, "p1", Status.out_for_delivery, Minute(530), "")
    try advance(history, "p1", Status.failed, Minute(540), "")
    let refused = try advance(history, "p1", Status.out_for_delivery, Minute(550), "") recover {
        () => false
        too_many_attempts(id) => id == "p1"
        TrackingError => false
    }
    try register(history, "p2", Minute(430))
    refused && status_counts(history) == ["created": 1, "failed": 1]
}

test "a long wait counts as the break" {
    let van = vehicle("v1", Kind.van, 800, 3000)
    let stops = stops_for([parcel("a", 130, 100, 100, Priority.standard, 600, 660)])
    let plan = timeline(depot(), van, stops, 480)
    plan.value.break_minutes == 30 && plan.value.break_start == Option.some(486) && plan.value.back == 608
}

test "the latest departure still reaches every window" {
    let van = vehicle("v1", Kind.van, 800, 3000)
    let stops = stops_for([parcel("a", 130, 100, 100, Priority.standard, 480, 600)])
    latest_departure(depot(), van, stops) == Option.some(593)
}

test "a credit never takes a quote below the minimum" {
    var price = Quote(RawQuote { order = "o1", lines = [], subtotal = 0, discount = 0, fuel = 0, total = 700 })
    let used = try apply_credit(price, 500, standard_tariff())
    used == 200 && price.value.total == 500
}

test "a word that should be a number is reported by position" {
    try parse_request(["depot", "1", "north"]) recover {
        r: Request => false
        bad_number(position, text) => position == 3 && text == "north"
        InputError => false
    }
}
