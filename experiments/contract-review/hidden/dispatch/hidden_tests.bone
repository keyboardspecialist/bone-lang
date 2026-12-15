module dispatch.hidden_tests

use dispatch.cli.InputError
use dispatch.cli.Request
use dispatch.cli.explain_input
use dispatch.cli.explain_parcels
use dispatch.cli.parse_parcel
use dispatch.cli.parse_request
use dispatch.cli.parse_vehicle
use dispatch.fleet.FleetError
use dispatch.fleet.Kind
use dispatch.fleet.RawVehicle
use dispatch.fleet.Vehicle
use dispatch.fleet.bike_parcel_limit
use dispatch.fleet.break_deadline
use dispatch.fleet.can_carry
use dispatch.fleet.find_vehicle
use dispatch.fleet.kind_name
use dispatch.fleet.kind_named
use dispatch.fleet.largest_first
use dispatch.fleet.required_break
use dispatch.fleet.running_cost
use dispatch.fleet.validate_fleet
use dispatch.fleet.working_minutes
use dispatch.geo.Point
use dispatch.geo.Speed
use dispatch.geo.Zone
use dispatch.geo.billable_kilometers
use dispatch.geo.distance
use dispatch.geo.drive_minutes
use dispatch.geo.format_blocks
use dispatch.geo.nearest
use dispatch.geo.point
use dispatch.geo.travel_minutes
use dispatch.geo.zone_limit
use dispatch.geo.zone_name
use dispatch.geo.zone_of
use dispatch.loading.LoadError
use dispatch.loading.add_parcel
use dispatch.loading.assigned_count
use dispatch.loading.empty_load
use dispatch.loading.fill_percent
use dispatch.loading.first_fit_decreasing
use dispatch.loading.fits
use dispatch.loading.heaviest_first
use dispatch.loading.load_of
use dispatch.loading.load_order
use dispatch.loading.move_parcel
use dispatch.loading.remaining_grams
use dispatch.loading.remaining_liters
use dispatch.loading.remove_parcel
use dispatch.loading.within_capacity
use dispatch.parcels.Grams
use dispatch.parcels.Liters
use dispatch.parcels.Order
use dispatch.parcels.Parcel
use dispatch.parcels.ParcelError
use dispatch.parcels.Priority
use dispatch.parcels.by_urgency
use dispatch.parcels.chargeable_grams
use dispatch.parcels.find_parcel
use dispatch.parcels.grams_per_liter
use dispatch.parcels.handling_minutes
use dispatch.parcels.max_parcels_per_order
use dispatch.parcels.more_urgent
use dispatch.parcels.parcel_ids
use dispatch.parcels.priority_name
use dispatch.parcels.priority_named
use dispatch.parcels.priority_rank
use dispatch.parcels.same_day_latest_end
use dispatch.parcels.total_grams
use dispatch.parcels.validate_orders
use dispatch.pricing.PricingError
use dispatch.pricing.Percent
use dispatch.pricing.Quote
use dispatch.pricing.RawQuote
use dispatch.pricing.apply_credit
use dispatch.pricing.format_money
use dispatch.pricing.handling_charge
use dispatch.pricing.parcel_fee
use dispatch.pricing.percent_of
use dispatch.pricing.priority_surcharge
use dispatch.pricing.quote
use dispatch.pricing.revenue
use dispatch.pricing.round_to_nickel
use dispatch.pricing.standard_tariff
use dispatch.pricing.volume_discount
use dispatch.pricing.weight_charge
use dispatch.pricing.zone_fee
use dispatch.reports.day_summary
use dispatch.reports.join_words
use dispatch.reports.manifest
use dispatch.reports.pad_left
use dispatch.reports.pad_right
use dispatch.reports.quote_lines
use dispatch.reports.share_percent
use dispatch.routing.Stop
use dispatch.routing.best_insertion
use dispatch.routing.by_closing_window
use dispatch.routing.cheapest_insertion
use dispatch.routing.improve_by_swaps
use dispatch.routing.insert_at
use dispatch.routing.insertion_cost
use dispatch.routing.leg_blocks
use dispatch.routing.nearest_neighbor
use dispatch.routing.route_ids
use dispatch.routing.same_stops
use dispatch.routing.stop_for
use dispatch.routing.stops_for
use dispatch.routing.swap_stops
use dispatch.routing.tour_blocks
use dispatch.schedule.ScheduleError
use dispatch.schedule.Timeline
use dispatch.schedule.check_route
use dispatch.schedule.day_cost
use dispatch.schedule.departure_for
use dispatch.schedule.fits_shift
use dispatch.schedule.latest_departure
use dispatch.schedule.on_time_count
use dispatch.schedule.plan_day
use dispatch.schedule.plan_route
use dispatch.schedule.route_minutes
use dispatch.schedule.timeline
use dispatch.schedule.total_late
use dispatch.schedule.total_wait
use dispatch.schedule.troubled_routes
use dispatch.time.Minute
use dispatch.time.TimeError
use dispatch.time.Window
use dispatch.time.ceil_div
use dispatch.time.checked_window
use dispatch.time.contains
use dispatch.time.format_clock
use dispatch.time.format_duration
use dispatch.time.format_window
use dispatch.time.free_windows
use dispatch.time.intersection
use dispatch.time.larger
use dispatch.time.length_of
use dispatch.time.merge_windows
use dispatch.time.minutes_late
use dispatch.time.overlaps
use dispatch.time.parse_clock
use dispatch.time.round_div
use dispatch.time.smaller
use dispatch.time.window
use dispatch.tracking.History
use dispatch.tracking.Status
use dispatch.tracking.TrackingError
use dispatch.tracking.advance
use dispatch.tracking.advance_all
use dispatch.tracking.allowed
use dispatch.tracking.attempts
use dispatch.tracking.current_status
use dispatch.tracking.empty_history
use dispatch.tracking.is_terminal
use dispatch.tracking.max_attempts
use dispatch.tracking.register
use dispatch.tracking.status_counts
use dispatch.tracking.status_name
use dispatch.tracking.history_lines
use dispatch.tracking.with_status

function item(id: Text, x: Int64, y: Int64, grams: Int64, priority: Priority, from: Int64, to: Int64) -> Parcel
effects { pure }
requires { grams > 0 && grams <= 40000 && from >= 0 && from < to && to <= 1440 && x >= 0 && x <= 500 && y >= 0 && y <= 500 }
{
    return Parcel { id = id, order = "o1", weight = Grams(grams), volume = Liters(2), priority = priority, destination = point(x, y), window = window(from, to), fragile = false, signature = false }
}

function plain(id: Text, x: Int64, y: Int64) -> Parcel
effects { pure }
requires { x >= 0 && x <= 500 && y >= 0 && y <= 500 }
{
    return item(id, x, y, 1000, Priority.standard, 480, 900)
}

function truck(id: Text, kind: Kind, kilograms: Int64, liters: Int64, start: Int64, end: Int64) -> Vehicle
effects { pure }
requires { kilograms > 0 && kilograms <= 3000 && liters > 0 && liters <= 20000 && start >= 0 && start < end && end <= 1440 }
{
    return Vehicle(RawVehicle { id = id, kind = kind, max_grams = kilograms * 1000, max_liters = liters, speed = Speed(30), cents_per_km = 35, cents_per_hour = 1500, shift = window(start, end) })
}

function van(id: Text) -> Vehicle
effects { pure }
{
    return truck(id, Kind.van, 800, 3000, 480, 1020)
}

function base() -> Point
effects { pure }
{
    return point(100, 100)
}

function loaded_history() -> History
effects { fails<TrackingError> }
{
    var history = empty_history()
    try register(history, "p1", Minute(420))
    try register(history, "p2", Minute(425))
    try register(history, "p3", Minute(430))
    try advance(history, "p1", Status.loaded, Minute(470), "v1")
    try advance(history, "p3", Status.loaded, Minute(470), "v1")
    return history
}

// time

test "smaller, larger and the two roundings" {
    smaller(3, -2) == -2 && larger(3, -2) == 3 && ceil_div(0, 5) == 0 && ceil_div(10, 5) == 2 && ceil_div(11, 5) == 3 && round_div(4, 10) == 0 && round_div(5, 10) == 1 && round_div(14, 10) == 1 && round_div(15, 10) == 2
}

test "window length and containment" {
    let w = window(480, 600)
    length_of(w) == 120 && contains(w, w) && !contains(w, window(470, 600)) && contains(w, window(500, 550))
}

test "overlap needs a shared minute" {
    overlaps(window(480, 601), window(600, 700)) && !overlaps(window(480, 600), window(600, 700)) && intersection(window(480, 700), window(500, 550)) == Option.some(window(500, 550))
}

test "minutes late counts past the last minute" {
    let w = window(540, 600)
    minutes_late(w, 0) == 0 && minutes_late(w, 599) == 0 && minutes_late(w, 600) == 1 && minutes_late(w, 660) == 61
}

test "merging empty, nested and separate windows" {
    let none: List<Window> = []
    merge_windows(none) == none && merge_windows([window(480, 700), window(500, 600)]) == [window(480, 700)] && merge_windows([window(700, 800), window(480, 500)]) == [window(480, 500), window(700, 800)]
}

test "free windows around busy time before, inside and after" {
    let outer = window(480, 600)
    let nothing: List<Window> = []
    free_windows(outer, nothing) == [outer] && free_windows(outer, [window(300, 400), window(700, 800)]) == [outer] && free_windows(outer, [window(400, 700)]) == nothing && free_windows(outer, [window(480, 500), window(590, 600)]) == [window(500, 590)]
}

test "checked windows report which end is wrong" {
    let low = try checked_window(-1, 10) recover {
        w: Window => false
        out_of_range(text) => text == "-1"
        TimeError => false
    }
    let high = try checked_window(100, 1441) recover {
        w: Window => false
        out_of_range(text) => text == "1441"
        TimeError => false
    }
    let fine = try checked_window(0, 1440) recover {
        w: Window => length_of(w) == 1440
        TimeError => false
    }
    low && high && fine
}

test "clock parsing edge cases" {
    let zero = try parse_clock("0")
    let padded = try parse_clock("0930")
    let letters = try parse_clock("9h30") recover {
        m: Int64 => false
        not_a_number(text) => text == "9h30"
        TimeError => false
    }
    let negative = try parse_clock("-5") recover {
        m: Int64 => false
        out_of_range(_) => true
        TimeError => false
    }
    let past_midnight = try parse_clock("2401") recover {
        m: Int64 => false
        out_of_range(_) => true
        TimeError => false
    }
    zero == 0 && padded == 570 && letters && negative && past_midnight
}

test "clock, window and duration formats" {
    format_clock(0) == "00:00" && format_clock(1510) == "25:10" && format_window(window(545, 1440)) == "09:05-24:00" && format_duration(0) == "0m" && format_duration(45) == "45m" && format_duration(60) == "1h00" && format_duration(125) == "2h05"
}

// geo

test "zone limits and the zone of a place on each boundary" {
    let d = base()
    zone_limit(Zone.central) == 30 && zone_limit(Zone.inner) == 80 && zone_limit(Zone.outer) == 200 && zone_limit(Zone.remote) == 1000 && zone_of(d, point(100, 100)) == Zone.central && zone_of(d, point(150, 130)) == Zone.inner && zone_of(d, point(150, 131)) == Zone.outer && zone_of(d, point(200, 200)) == Zone.outer && zone_of(d, point(200, 201)) == Zone.remote
}

test "zone names" {
    zone_name(Zone.central) == "central" && zone_name(Zone.inner) == "inner" && zone_name(Zone.outer) == "outer" && zone_name(Zone.remote) == "remote"
}

test "travel and drive minutes round up" {
    travel_minutes(100, Speed(60)) == 10 && travel_minutes(7, Speed(120)) == 1 && travel_minutes(1, Speed(5)) == 2 && drive_minutes(point(0, 0), point(10, 10), Speed(30)) == 4 && distance(point(0, 500), point(500, 0)) == 1000
}

test "the nearest place, the first on a tie" {
    let origin = point(0, 0)
    let none: List<Point> = []
    nearest(origin, none) == Option.none && nearest(origin, [point(5, 0), point(0, 5)]) == Option.some(0) && nearest(origin, [point(5, 0), point(0, 5), point(1, 1)]) == Option.some(2)
}

test "kilometers for print and for billing" {
    format_blocks(123) == "12.3 km" && format_blocks(5) == "0.5 km" && format_blocks(0) == "0.0 km" && billable_kilometers(0) == 0 && billable_kilometers(1) == 1 && billable_kilometers(10) == 1 && billable_kilometers(11) == 2
}

// parcels

test "chargeable weight is the larger of weight and volume" {
    var p = item("a", 0, 0, 3000, Priority.standard, 480, 600)
    let heavy = chargeable_grams(p)
    p.volume = Liters(20)
    grams_per_liter() == 200 && heavy == 3000 && chargeable_grams(p) == 4000
}

test "priority ranks, names and lookup" {
    priority_rank(Priority.standard) == 0 && priority_rank(Priority.express) == 1 && priority_rank(Priority.same_day) == 2 && priority_name(Priority.same_day) == "same-day" && priority_named("same-day") == Option.some(Priority.same_day) && priority_named("express") == Option.some(Priority.express) && priority_named("Express") == Option.none && priority_named("same_day") == Option.none
}

test "handling minutes per flag" {
    var p = plain("a", 0, 0)
    let bare = handling_minutes(p)
    p.signature = true
    let signed = handling_minutes(p)
    p.fragile = true
    bare == 2 && signed == 5 && handling_minutes(p) == 6
}

test "totals of weight and volume" {
    var b = item("b", 0, 0, 2500, Priority.standard, 480, 600)
    b.volume = Liters(7)
    let parcels = [item("a", 0, 0, 1000, Priority.standard, 480, 600), b]
    let none: List<Parcel> = []
    total_grams(parcels) == 3500 && total_grams(none) == 0
}

test "urgency ties fall to the smaller id" {
    let a = item("a", 0, 0, 100, Priority.express, 480, 600)
    let b = item("b", 0, 0, 100, Priority.express, 480, 600)
    let s = item("s", 0, 0, 100, Priority.same_day, 480, 1000)
    more_urgent(a, b) && !more_urgent(b, a) && !more_urgent(a, a) && more_urgent(s, a) && parcel_ids(by_urgency([b, s, a])) == ["s", "a", "b"]
}

test "finding a parcel by id" {
    let parcels = [plain("a", 0, 0), plain("b", 1, 1)]
    let found = try find_parcel(parcels, "b")
    let missing = try find_parcel(parcels, "z") recover {
        p: Parcel => false
        unknown_parcel(id) => id == "z"
        ParcelError => false
    }
    found.destination == point(1, 1) && missing
}

test "same-day windows must close by 21:00" {
    let late = Order { id = "o1", customer = "c", parcels = [item("p", 0, 0, 100, Priority.same_day, 700, 1261)] }
    let edge = Order { id = "o1", customer = "c", parcels = [item("p", 0, 0, 100, Priority.same_day, 540, 1260)] }
    let refused = try validate_orders([late], 420) recover {
        () => false
        too_late_for_same_day(id) => id == "p"
        ParcelError => false
    }
    let accepted = try validate_orders([edge], 420) recover {
        () => true
        ParcelError => false
    }
    same_day_latest_end() == 1260 && refused && accepted
}

test "orders are checked in turn: duplicate id, then empty, then ownership" {
    let empty = Order { id = "o1", customer = "c", parcels = [] }
    let first = Order { id = "o1", customer = "c", parcels = [plain("a", 0, 0)] }
    let stranger = Order { id = "o2", customer = "c", parcels = [plain("b", 0, 0)] }
    let duplicate = try validate_orders([first, empty], 0) recover {
        () => false
        duplicate_order(id) => id == "o1"
        ParcelError => false
    }
    let hollow = try validate_orders([empty], 0) recover {
        () => false
        empty_order(id) => id == "o1"
        ParcelError => false
    }
    let wrong = try validate_orders([first, stranger], 0) recover {
        () => false
        wrong_order(parcel, order) => parcel == "b" && order == "o2"
        ParcelError => false
    }
    duplicate && hollow && wrong
}

test "an order may hold at most forty parcels" {
    var parcels: List<Parcel> = []
    for i in 0 .. 41 {
        parcels += [plain("p" + to_text(i), 0, 0)]
    }
    let order = Order { id = "o1", customer = "c", parcels = parcels }
    let refused = try validate_orders([order], 0) recover {
        () => false
        too_many_parcels(id) => id == "o1"
        ParcelError => false
    }
    var forty = order
    forty.parcels = []
    for i in 0 .. 40 {
        forty.parcels += [parcels[i]]
    }
    let accepted = try validate_orders([forty], 0) recover {
        () => true
        ParcelError => false
    }
    max_parcels_per_order() == 40 && refused && accepted && explain_parcels(ParcelError.too_many_parcels("big")) == "order big has more parcels than one order may hold"
}

// tracking

test "tracking constants and names" {
    max_attempts() == 3 && length(empty_history().value) == 0 && status_name(Status.out_for_delivery) == "out-for-delivery" && status_name(Status.returned) == "returned" && is_terminal(Status.delivered) && is_terminal(Status.returned) && !is_terminal(Status.failed)
}

test "the transitions that are allowed" {
    allowed(Status.created, Status.loaded) && !allowed(Status.created, Status.delivered) && allowed(Status.loaded, Status.created) && allowed(Status.loaded, Status.out_for_delivery) && !allowed(Status.loaded, Status.delivered) && allowed(Status.out_for_delivery, Status.failed) && allowed(Status.failed, Status.returned) && allowed(Status.failed, Status.out_for_delivery) && !allowed(Status.delivered, Status.returned) && !allowed(Status.returned, Status.created)
}

test "a parcel cannot be registered twice" {
    var history = try loaded_history()
    try register(history, "p1", Minute(500)) recover {
        () => false
        already_registered(id) => id == "p1" && length(history.value) == 3
        TrackingError => false
    }
}

test "events, status and attempts of a parcel" {
    var history = try loaded_history()
    try advance(history, "p1", Status.out_for_delivery, Minute(480), "")
    try advance(history, "p1", Status.failed, Minute(500), "nobody home")
    try advance(history, "p1", Status.out_for_delivery, Minute(600), "")
    let events = history.value["p1"]
    let status = try current_status(history, "p1")
    let tries = try attempts(history, "p1")
    let fresh = try attempts(history, "p2")
    length(events) == 5 && events[2].note == "" && events[3].note == "nobody home" && status == Status.out_for_delivery && tries == 2 && fresh == 0
}

test "an unknown parcel has no events" {
    let history = try loaded_history()
    let events = try history_lines(history, "zz") recover {
        e: List<Text> => false
        unknown_parcel(id) => id == "zz"
        TrackingError => false
    }
    let status = try current_status(history, "zz") recover {
        s: Status => false
        unknown_parcel(_) => true
        TrackingError => false
    }
    events && status
}

test "an event may not go back in time" {
    var history = try loaded_history()
    try advance(history, "p1", Status.out_for_delivery, Minute(469), "") recover {
        () => false
        out_of_order(id, at) => id == "p1" && at == 469
        TrackingError => false
    }
}

test "an event at the same minute is accepted" {
    var history = try loaded_history()
    try advance(history, "p1", Status.out_for_delivery, Minute(470), "")
    try current_status(history, "p1") == Status.out_for_delivery
}

test "advancing an unknown parcel fails" {
    var history = try loaded_history()
    try advance(history, "nope", Status.loaded, Minute(500), "") recover {
        () => false
        unknown_parcel(id) => id == "nope"
        TrackingError => false
    }
}

test "advance all changes every parcel or none" {
    var history = try loaded_history()
    let before = history
    let failed = try advance_all(history, ["p1", "p2", "p3"], Status.out_for_delivery, Minute(480)) recover {
        () => false
        illegal_transition(id, from, to) => id == "p2" && from == Status.created && to == Status.out_for_delivery
        TrackingError => false
    }
    try advance_all(history, ["p1", "p3"], Status.out_for_delivery, Minute(480))
    failed && before != history && with_status(history, Status.out_for_delivery) == ["p1", "p3"]
}

test "parcels by status in registration order, and the counts" {
    let history = try loaded_history()
    with_status(history, Status.loaded) == ["p1", "p3"] && with_status(history, Status.created) == ["p2"] && with_status(history, Status.delivered) == [] && status_counts(history) == ["created": 1, "loaded": 2] && keys(status_counts(history)) == ["created", "loaded"]
}

test "a timeline prints the time, status and note" {
    let history = try loaded_history()
    let lines = try history_lines(history, "p1")
    lines == ["07:00 created", "07:50 loaded - v1"]
}

// fleet

test "what a bike may carry" {
    let bike = truck("b1", Kind.bike, 30, 120, 480, 900)
    var p = item("p", 0, 0, 5000, Priority.standard, 480, 600)
    let at_limit = can_carry(bike, p)
    p.weight = Grams(5001)
    let over_limit = can_carry(bike, p)
    p.weight = Grams(1000)
    p.volume = Liters(26)
    bike_parcel_limit() == 5000 && at_limit && !over_limit && !can_carry(bike, p)
}

test "a van carries fragile parcels but not one larger than itself" {
    let small = truck("s", Kind.van, 10, 50, 480, 900)
    var p = item("p", 0, 0, 9000, Priority.standard, 480, 600)
    p.fragile = true
    let fragile = can_carry(small, p)
    p.weight = Grams(11000)
    let heavy = can_carry(small, p)
    p.weight = Grams(1000)
    p.volume = Liters(51)
    fragile && !heavy && !can_carry(small, p)
}

test "kind names and lookup" {
    kind_name(Kind.bike) == "bike" && kind_name(Kind.truck) == "truck" && kind_named("van") == Option.some(Kind.van) && kind_named("lorry") == Option.none
}

test "working minutes leave out the break" {
    break_deadline() == 300 && required_break(0) == 0 && required_break(900) == 45 && working_minutes(van("v")) == 510 && working_minutes(truck("t", Kind.truck, 100, 100, 480, 840)) == 360 && working_minutes(truck("t", Kind.truck, 100, 100, 480, 1100)) == 575
}

test "running cost rounds both parts up" {
    let v = van("v")
    running_cost(v, 0, 0) == 0 && running_cost(v, 10, 1) == 35 + 25 && running_cost(v, 1, 61) == 35 + 1525 && running_cost(v, 11, 0) == 70
}

test "finding a vehicle by id" {
    let fleet = [van("a"), van("b")]
    let found = try find_vehicle(fleet, "b")
    let missing = try find_vehicle(fleet, "c") recover {
        v: Vehicle => false
        unknown_vehicle(id) => id == "c"
        FleetError => false
    }
    found.value.id == "b" && missing
}

test "a fleet must be non-empty and have unique ids" {
    let none: List<Vehicle> = []
    let empty = try validate_fleet(none) recover {
        () => false
        empty_fleet => true
        FleetError => false
    }
    let twice = try validate_fleet([van("a"), van("b"), van("a")]) recover {
        () => false
        duplicate_vehicle(id) => id == "a"
        FleetError => false
    }
    let fine = try validate_fleet([van("a"), van("b")]) recover {
        () => true
        FleetError => false
    }
    empty && twice && fine
}

test "largest first breaks ties by volume, then by id" {
    let fleet = [truck("c", Kind.van, 500, 100, 480, 900), truck("b", Kind.van, 500, 200, 480, 900), truck("a", Kind.van, 500, 100, 480, 900), truck("big", Kind.truck, 900, 10, 480, 900)]
    var ids: List<Text> = []
    for v in largest_first(fleet) {
        ids += [v.value.id]
    }
    ids == ["big", "b", "a", "c"]
}

// loading

test "an empty load and what remains" {
    let v = truck("s", Kind.van, 10, 100, 480, 900)
    var load = empty_load(v)
    let empty = remaining_grams(load, v) == 10000 && remaining_liters(load, v) == 100
    try add_parcel(load, v, item("a", 0, 0, 4000, Priority.standard, 480, 600))
    empty && remaining_grams(load, v) == 6000 && remaining_liters(load, v) == 98 && load.value.grams == 4000 && within_capacity(load, v)
}

test "fits checks weight, volume and the kind of vehicle" {
    let v = truck("s", Kind.van, 10, 3, 480, 900)
    var load = empty_load(v)
    try add_parcel(load, v, item("a", 0, 0, 4000, Priority.standard, 480, 600))
    fits(load, v, item("b", 0, 0, 6000, Priority.standard, 480, 600)) == false && fits(empty_load(v), v, item("b", 0, 0, 6000, Priority.standard, 480, 600))
}

test "adding to the wrong vehicle's load" {
    let a = van("a")
    var load = empty_load(van("b"))
    try add_parcel(load, a, plain("p", 0, 0)) recover {
        () => false
        wrong_vehicle(id) => id == "a"
        LoadError => false
    }
}

test "adding a parcel twice is refused before anything else" {
    let bike = truck("b", Kind.bike, 30, 120, 480, 900)
    var load = empty_load(bike)
    try add_parcel(load, bike, plain("p", 0, 0))
    var again = plain("p", 0, 0)
    again.fragile = true
    try add_parcel(load, bike, again) recover {
        () => false
        already_loaded(id) => id == "p"
        LoadError => false
    }
}

test "a bike refuses a fragile parcel and volume is checked" {
    let bike = truck("b", Kind.bike, 30, 5, 480, 900)
    var load = empty_load(bike)
    var glass = plain("g", 0, 0)
    glass.fragile = true
    let refused = try add_parcel(load, bike, glass) recover {
        () => false
        not_carriable(v, p) => v == "b" && p == "g"
        LoadError => false
    }
    try add_parcel(load, bike, plain("a", 0, 0))
    try add_parcel(load, bike, plain("b", 0, 0))
    let full = try add_parcel(load, bike, plain("c", 0, 0)) recover {
        () => false
        over_volume(v, excess) => v == "b" && excess == 1
        LoadError => false
    }
    refused && full && length(load.value.parcels) == 2
}

test "removing a parcel gives it back and lowers the totals" {
    let v = van("v")
    var load = empty_load(v)
    try add_parcel(load, v, item("a", 0, 0, 1500, Priority.standard, 480, 600))
    try add_parcel(load, v, item("b", 0, 0, 2500, Priority.standard, 480, 600))
    let removed = try remove_parcel(load, "a")
    let missing = try remove_parcel(load, "a") recover {
        p: Parcel => false
        not_loaded(id) => id == "a"
        LoadError => false
    }
    removed.weight.value == 1500 && load.value.grams == 2500 && load.value.liters == 2 && missing
}

test "heaviest first by chargeable weight, then id" {
    var bulky = item("bulky", 0, 0, 100, Priority.standard, 480, 600)
    bulky.volume = Liters(30)
    let parcels = [item("b", 0, 0, 3000, Priority.standard, 480, 600), item("a", 0, 0, 3000, Priority.standard, 480, 600), bulky]
    parcel_ids(heaviest_first(parcels)) == ["bulky", "a", "b"]
}

test "first fit decreasing keeps a load per vehicle and respects bikes" {
    let fleet = [truck("bike", Kind.bike, 30, 120, 480, 900), truck("van", Kind.van, 5, 100, 480, 900)]
    var glass = item("glass", 0, 0, 1000, Priority.standard, 480, 600)
    glass.fragile = true
    let parcels = [glass, item("x", 0, 0, 4000, Priority.standard, 480, 600), item("y", 0, 0, 2000, Priority.standard, 480, 600)]
    let assignment = first_fit_decreasing(parcels, fleet)
    let bike_load = assignment.loads[0]
    let van_load = assignment.loads[1]
    length(assignment.loads) == 2 && bike_load.value.vehicle == "bike" && parcel_ids(bike_load.value.parcels) == ["x", "y"] && parcel_ids(van_load.value.parcels) == ["glass"] && length(assignment.unassigned) == 0 && assigned_count(assignment) == 3
}

test "first fit decreasing with no fleet leaves everything unassigned" {
    let none: List<Vehicle> = []
    let assignment = first_fit_decreasing([plain("a", 0, 0)], none)
    length(assignment.loads) == 0 && parcel_ids(assignment.unassigned) == ["a"] && assigned_count(assignment) == 0
}

test "the load of a vehicle" {
    let assignment = first_fit_decreasing([plain("a", 0, 0)], [van("v1"), van("v2")])
    let first = match load_of(assignment, "v1") {
        some(load) => parcel_ids(load.value.parcels) == ["a"]
        none => false
    }
    let second = match load_of(assignment, "v2") {
        some(load) => length(load.value.parcels) == 0
        none => false
    }
    first && second && load_of(assignment, "v3") == Option.none
}

test "moving a parcel between vehicles" {
    let one = van("v1")
    let two = van("v2")
    var assignment = first_fit_decreasing([plain("a", 0, 0), plain("b", 0, 0)], [one, two])
    try move_parcel(assignment, "a", two)
    let moved = match load_of(assignment, "v2") {
        some(load) => parcel_ids(load.value.parcels) == ["a"] && load.value.grams == 1000
        none => false
    }
    try move_parcel(assignment, "a", two)
    let unknown = try move_parcel(assignment, "zz", two) recover {
        () => false
        not_loaded(id) => id == "zz"
        LoadError => false
    }
    let nowhere = try move_parcel(assignment, "a", van("v9")) recover {
        () => false
        unknown_vehicle(id) => id == "v9"
        LoadError => false
    }
    moved && unknown && nowhere && assigned_count(assignment) == 2
}

test "moving into a vehicle that is full fails and changes nothing" {
    let small = truck("small", Kind.van, 1, 100, 480, 900)
    let big = van("big")
    var assignment = first_fit_decreasing([item("a", 0, 0, 900, Priority.standard, 480, 600), item("c", 0, 0, 600, Priority.standard, 480, 600)], [small, big])
    try move_parcel(assignment, "c", small)
    let before = assignment
    let refused = try move_parcel(assignment, "a", small) recover {
        () => false
        over_weight(v, excess) => v == "small" && excess == 500
        LoadError => false
    }
    refused && assignment == before
}

test "fill percent is the fuller of weight and volume" {
    let v = truck("s", Kind.van, 10, 100, 480, 900)
    var load = empty_load(v)
    try add_parcel(load, v, item("a", 0, 0, 7000, Priority.standard, 480, 600))
    let by_weight = fill_percent(load, v)
    var bulky = item("b", 0, 0, 100, Priority.standard, 480, 600)
    bulky.volume = Liters(90)
    var other = empty_load(v)
    try add_parcel(other, v, bulky)
    by_weight == 70 && fill_percent(other, v) == 90 && fill_percent(empty_load(v), v) == 0
}

// routing

test "a stop carries the parcel's place, window and handling" {
    var p = item("p", 120, 130, 1000, Priority.standard, 500, 700)
    p.fragile = true
    p.signature = true
    let stop = stop_for(p)
    stop.parcel == "p" && stop.place == point(120, 130) && stop.window == window(500, 700) && stop.service.value == 6
}

test "same stops ignores order but not repetition" {
    let a = stop_for(plain("a", 1, 1))
    let b = stop_for(plain("b", 2, 2))
    same_stops([a, b], [b, a]) && !same_stops([a, a], [a, b]) && !same_stops([a], [a, b])
}

test "legs and tour length" {
    let route = stops_for([plain("a", 110, 100), plain("b", 110, 110)])
    let none: List<Stop> = []
    leg_blocks(base(), route) == [10, 10, 20] && leg_blocks(base(), none) == [] && tour_blocks(base(), none) == 0 && route_ids(route) == ["a", "b"]
}

test "ordering by closing window is stable" {
    let stops = stops_for([item("a", 0, 0, 100, Priority.standard, 480, 900), item("b", 0, 0, 100, Priority.standard, 480, 700), item("c", 0, 0, 100, Priority.standard, 600, 900)])
    route_ids(by_closing_window(stops)) == ["b", "a", "c"]
}

test "nearest neighbor ties go to the earlier window, then the smaller id" {
    let stops = stops_for([item("z", 110, 100, 100, Priority.standard, 480, 900), item("y", 100, 110, 100, Priority.standard, 480, 800), item("x", 90, 100, 100, Priority.standard, 480, 900)])
    route_ids(nearest_neighbor(base(), stops)) == ["y", "x", "z"]
}

test "insertion cost and the best position" {
    let route = stops_for([plain("a", 110, 100)])
    let stop = stop_for(plain("s", 120, 100))
    let choice = best_insertion(base(), route, stop)
    let none: List<Stop> = []
    insertion_cost(base(), route, stop, 0) == 20 && insertion_cost(base(), route, stop, 1) == 20 && choice == (0, 20) && best_insertion(base(), none, stop) == (0, 40)
}

test "insert at the front, the middle and the end" {
    let route = stops_for([plain("a", 0, 0), plain("b", 0, 0)])
    let s = stop_for(plain("s", 0, 0))
    route_ids(insert_at(route, s, 0)) == ["s", "a", "b"] && route_ids(insert_at(route, s, 1)) == ["a", "s", "b"] && route_ids(insert_at(route, s, 2)) == ["a", "b", "s"]
}

test "cheapest insertion builds a short tour" {
    let none: List<Stop> = []
    let stops = stops_for([plain("a", 110, 100), plain("far", 140, 140), plain("b", 140, 100), plain("c", 100, 140)])
    let route = cheapest_insertion(base(), stops)
    cheapest_insertion(base(), none) == none && tour_blocks(base(), route) == 160 && route_ids(route) == ["a", "b", "far", "c"]
}

test "swapping two stops" {
    let route = stops_for([plain("a", 0, 0), plain("b", 0, 0), plain("c", 0, 0)])
    route_ids(swap_stops(route, 0, 2)) == ["c", "b", "a"] && route_ids(swap_stops(route, 1, 1)) == ["a", "b", "c"]
}

test "improving a bad route by swaps" {
    let route = stops_for([plain("a", 110, 100), plain("c", 130, 100), plain("b", 120, 100), plain("d", 140, 100)])
    let improved = improve_by_swaps(base(), route)
    tour_blocks(base(), route) == 100 && tour_blocks(base(), improved) == 80 && route_ids(improved) == ["d", "c", "b", "a"]
}

// schedule

test "a break is taken before the leg that passes the deadline" {
    let v = van("v1")
    let route = stops_for([plain("a", 130, 100)])
    let plan = timeline(base(), v, route, 776)
    let before = timeline(base(), v, route, 770)
    plan.value.break_start == Option.some(776) && plan.value.visits[0].value.arrival == 812 && plan.value.back == 820 && before.value.break_start == Option.some(778) && before.value.back == 814
}

test "a route over several stops adds up waits and lateness" {
    let v = van("v1")
    let route = stops_for([item("a", 130, 100, 100, Priority.standard, 480, 485), item("b", 160, 100, 100, Priority.standard, 600, 700)])
    let plan = timeline(base(), v, route, 480)
    plan.value.visits[0].value.late == 2 && plan.value.visits[1].value.arrival == 494 && plan.value.visits[1].value.wait == 106 && total_late(plan) == 2 && total_wait(plan) == 106 && on_time_count(plan) == 1 && route_minutes(plan) == 602 + 12 - 480 && plan.value.break_start == Option.some(494)
}

test "fits shift: depart early, overrun and the break owed after return" {
    let v = truck("v", Kind.van, 100, 100, 480, 900)
    let route = stops_for([plain("a", 130, 100)])
    let early = timeline(base(), v, route, 470)
    let fine = timeline(base(), v, route, 480)
    let tight = truck("t", Kind.van, 100, 100, 480, 860)
    let late = timeline(base(), tight, route, 846)
    !fits_shift(early, v) && fits_shift(fine, v) && fine.value.break_minutes == 30 && fine.value.break_start == Option.none && !fits_shift(late, tight)
}

test "check route reports leaving before the shift" {
    try check_route(base(), van("v"), stops_for([plain("a", 130, 100)]), 470) recover {
        t: Timeline => false
        before_shift(at) => at == 470
        ScheduleError => false
    }
}

test "check route reports a missed break" {
    try check_route(base(), van("v"), stops_for([plain("a", 130, 100)]), 800) recover {
        t: Timeline => false
        break_missed(worked) => worked == 320
        ScheduleError => false
    }
}

test "check route reports an overrun shift" {
    let short = truck("s", Kind.van, 100, 100, 480, 600)
    try check_route(base(), short, stops_for([plain("far", 400, 100)]), 480) recover {
        t: Timeline => false
        shift_overrun(minutes) => minutes == 2
        ScheduleError => false
    }
}

test "check route returns the timeline when all is well" {
    let route = stops_for([plain("a", 130, 100)])
    let plan = try check_route(base(), van("v"), route, 480)
    plan == timeline(base(), van("v"), route, 480)
}

test "latest departure: none, the search end, and a bound in between" {
    let v = van("v")
    let none: List<Stop> = []
    let hopeless = stops_for([item("a", 130, 100, 100, Priority.standard, 480, 485)])
    let bounded = stops_for([item("a", 130, 100, 100, Priority.standard, 480, 700)])
    latest_departure(base(), v, hopeless) == Option.none && latest_departure(base(), v, none) == Option.some(990) && latest_departure(base(), v, bounded) == Option.some(693)
}

test "departure waits for the first window" {
    let v = van("v")
    let none: List<Stop> = []
    departure_for(base(), v, stops_for([item("a", 130, 100, 100, Priority.standard, 600, 700)])) == 594 && departure_for(base(), v, stops_for([plain("a", 130, 100)])) == 480 && departure_for(base(), v, none) == 480
}

test "plan route gives the tour, the timeline and the cost" {
    let route = plan_route(base(), van("v1"), [plain("a", 120, 100), item("b", 100, 130, 2000, Priority.express, 480, 900)])
    route.value.vehicle == "v1" && route.value.blocks == 100 && route.value.cost == 350 + 600 && route.value.timeline.value.depart == 480 && route_minutes(route.value.timeline) == 24
}

test "plan route prefers a route that is on time over a shorter one" {
    let parcels = [item("near", 105, 100, 100, Priority.standard, 480, 1000), item("far", 200, 100, 100, Priority.standard, 480, 501)]
    let route = plan_route(base(), van("v1"), parcels)
    route_ids(route.value.stops) == ["far", "near"] && total_late(route.value.timeline) == 0
}

test "plan day leaves out empty vehicles and reports trouble" {
    let fleet = [van("v1"), van("v2"), truck("tiny", Kind.van, 1, 10, 480, 900)]
    let parcels = [item("big", 120, 100, 30000, Priority.standard, 480, 900), item("late", 130, 100, 1000, Priority.standard, 480, 482)]
    let plan = plan_day(base(), fleet, parcels)
    length(plan.routes) == 1 && plan.routes[0].value.vehicle == "v1" && troubled_routes(plan, fleet) == ["v1"] && day_cost(plan) == plan.routes[0].value.cost
}

test "plan day gives one route per loaded vehicle even when ids repeat" {
    let fleet = [truck("v", Kind.van, 1, 100, 480, 900), truck("v", Kind.van, 1, 100, 480, 900)]
    let plan = plan_day(base(), fleet, [item("a", 110, 100, 900, Priority.standard, 480, 900), item("b", 120, 100, 800, Priority.standard, 480, 900)])
    length(plan.routes) == 2 && route_ids(plan.routes[0].value.stops) == ["a"] && route_ids(plan.routes[1].value.stops) == ["b"]
}

// pricing

test "the standard tariff and its zone fees" {
    let t = standard_tariff()
    zone_fee(t, Zone.central) == 450 && zone_fee(t, Zone.inner) == 650 && zone_fee(t, Zone.outer) == 950 && zone_fee(t, Zone.remote) == 1500 && t.value.fuel_percent == 8 && t.value.minimum == 500
}

test "percentages round a half up" {
    percent_of(1000, Percent(8)) == 80 && percent_of(1, Percent(50)) == 1 && percent_of(1, Percent(49)) == 0 && percent_of(0, Percent(100)) == 0 && percent_of(999, Percent(100)) == 999
}

test "weight tiers at each boundary" {
    weight_charge(0) == 0 && weight_charge(5000) == 150 && weight_charge(5001) == 350 && weight_charge(11000) == 410 && weight_charge(11001) == 470 && weight_charge(40000) == 350 + 30 * 60
}

test "priority surcharges" {
    priority_surcharge(Priority.standard, 950) == 0 && priority_surcharge(Priority.express, 450) == 225 && priority_surcharge(Priority.express, 451) == 226 && priority_surcharge(Priority.same_day, 450) == 800 && priority_surcharge(Priority.same_day, 1500) == 1500
}

test "handling charges per flag" {
    var p = plain("p", 0, 0)
    let bare = handling_charge(p)
    p.fragile = true
    let fragile = handling_charge(p)
    p.signature = true
    bare == 0 && fragile == 250 && handling_charge(p) == 350
}

test "a parcel fee adds its parts" {
    var p = item("p", 110, 100, 6000, Priority.express, 480, 900)
    p.fragile = true
    let line = parcel_fee(standard_tariff(), base(), p)
    line.zone == Zone.central && line.base == 450 && line.weight == 350 && line.priority == 225 && line.handling == 250 && line.total == 1275
}

test "volume discounts by number of parcels" {
    volume_discount(0).value == 0 && volume_discount(1).value == 0 && volume_discount(2).value == 5 && volume_discount(4).value == 5 && volume_discount(5).value == 10 && volume_discount(9).value == 10 && volume_discount(10).value == 15
}

test "rounding to five cents at the halves" {
    round_to_nickel(0) == 0 && round_to_nickel(2) == 0 && round_to_nickel(3) == 5 && round_to_nickel(7) == 5 && round_to_nickel(8) == 10
}

test "a small order pays the minimum" {
    let order = Order { id = "o1", customer = "c", parcels = [plain("a", 110, 100)] }
    let price = try quote(standard_tariff(), base(), order)
    price.value.subtotal == 450 && price.value.discount == 0 && price.value.fuel == 36 && price.value.total == 500
}

test "a larger order with the ten-parcel discount" {
    var parcels: List<Parcel> = []
    for i in 0 .. 10 {
        parcels += [plain("p" + to_text(i), 150, 100)]
    }
    let order = Order { id = "o9", customer = "c", parcels = parcels }
    let price = try quote(standard_tariff(), base(), order)
    price.value.subtotal == 6500 && price.value.discount == 975 && price.value.fuel == 442 && price.value.total == 5965 && length(price.value.lines) == 10
}

test "an order with no parcels cannot be priced" {
    try quote(standard_tariff(), base(), Order { id = "o1", customer = "c", parcels = [] }) recover {
        q: Quote => false
        empty_order(id) => id == "o1"
        PricingError => false
    }
}

test "credits: too large, partly used, and none" {
    var price = Quote(RawQuote { order = "o1", lines = [], subtotal = 0, discount = 0, fuel = 0, total = 900 })
    let refused = try apply_credit(price, 901, standard_tariff()) recover {
        n: Int64 => false
        credit_too_large(credit, total) => credit == 901 && total == 900
        PricingError => false
    }
    let nothing = try apply_credit(price, 0, standard_tariff())
    let used = try apply_credit(price, 100, standard_tariff())
    refused && nothing == 0 && used == 100 && price.value.total == 800
}

test "revenue and money formats" {
    let a = Quote(RawQuote { order = "a", lines = [], subtotal = 0, discount = 0, fuel = 0, total = 500 })
    let b = Quote(RawQuote { order = "b", lines = [], subtotal = 0, discount = 0, fuel = 0, total = 1255 })
    let none: List<Quote> = []
    revenue([a, b]) == 1755 && revenue(none) == 0 && format_money(0) == "0.00" && format_money(100000) == "1000.00" && format_money(-5) == "-0.05"
}

// reports

test "padding and joining" {
    pad_left("7", 3) == "  7" && pad_left("1234", 3) == "1234" && pad_right("abcdef", 3) == "abcdef" && pad_right("", 2) == "  " && join_words([]) == "" && join_words(["a"]) == "a" && join_words(["a", "b", "c"]) == "a b c"
}

test "share percent rounds and treats nothing as all" {
    share_percent(0, 0) == 100 && share_percent(1, 3) == 33 && share_percent(2, 3) == 67 && share_percent(1, 2) == 50 && share_percent(0, 5) == 0
}

test "a manifest for one stop" {
    let v = van("v1")
    let parcels = [item("a", 130, 100, 1000, Priority.standard, 540, 600)]
    let plan = plan_day(base(), [v], parcels)
    manifest(v, plan.routes[0], parcels) == ["manifest v1 (van)", "depart 08:54 back 09:08 distance 6.0 km cost 5.60", "load order: a", " 1. a        arrive 09:00 start 09:00 window 09:00-10:00", "break 30m after return"]
}

test "a manifest shows waits, lateness, flags and the break" {
    let v = van("v1")
    var signed = item("b", 160, 100, 100, Priority.standard, 600, 700)
    signed.signature = true
    let parcels = [item("a", 130, 100, 100, Priority.standard, 480, 485), signed]
    let route = plan_route(base(), v, parcels)
    let lines = manifest(v, route, parcels)
    lines[2] == "load order: b a" && lines[3] == " 1. a        arrive 08:06 start 08:06 LATE 2m window 08:00-08:05" && lines[4] == " 2. b        arrive 08:14 start 10:00 wait 1h46 window 10:00-11:40 signature" && lines[5] == "break 08:14 for 30m"
}

test "a day summary for one route" {
    let v = van("v1")
    let parcels = [item("a", 130, 100, 1000, Priority.standard, 540, 600)]
    let plan = plan_day(base(), [v], parcels)
    let none: List<Quote> = []
    day_summary(plan, [v], none, empty_history()) == ["day summary: 1 route", "v1       stops 1 6.0 km full 0% on time 1/1 cost 5.60", "unassigned: none", "on time 100%", "revenue 0.00 cost 5.60 margin -5.60"]
}

test "a day summary with unassigned parcels, lateness and statuses" {
    let v = van("v1")
    let parcels = [item("a", 130, 100, 100, Priority.standard, 480, 485), item("heavy", 0, 0, 40000, Priority.standard, 480, 900)]
    let small = truck("v1", Kind.van, 10, 100, 480, 1020)
    let plan = plan_day(base(), [small], parcels)
    let history = try loaded_history()
    let lines = day_summary(plan, [small], [], history)
    lines[2] == "unassigned: heavy" && lines[3] == "on time 0% (2m late in all)" && lines[5] == "status: created 1 loaded 2" && length(lines) == 6 && v.value.id == "v1"
}

test "quote lines" {
    let order = Order { id = "o1", customer = "c", parcels = [plain("a", 110, 100), item("b", 160, 100, 1000, Priority.express, 480, 900)] }
    let price = try quote(standard_tariff(), base(), order)
    quote_lines(price) == ["quote o1", "  a        central     4.50", "  b        inner       9.75 incl. priority 3.25", "  subtotal 14.25 discount -0.71 fuel 1.08 total 14.60"]
}

// cli parsing

test "a vehicle is read from its words" {
    let words = ["v1", "bike", "30", "120", "18", "900", "1300", "0", "1500"]
    let v = try parse_vehicle(words, 0)
    v.value.kind == Kind.bike && v.value.max_grams == 30000 && v.value.max_liters == 120 && v.value.speed.value == 18 && v.value.shift == window(540, 780) && v.value.cents_per_hour == 1500
}

test "a vehicle with a shift that ends before it starts" {
    try parse_vehicle(["v1", "van", "800", "3000", "40", "1700", "800", "35", "2400"], 0) recover {
        v: Vehicle => false
        bad_time(position, text) => position == 7 && text == "800"
        InputError => false
    }
}

test "a parcel is read with its flags and the index after it" {
    let words = ["p1", "10", "20", "1500", "4", "same-day", "1000", "1400", "signature", "fragile", "parcel"]
    let read = try parse_parcel(words, 0, "o7")
    read.1 == 10 && read.0.order == "o7" && read.0.signature && read.0.fragile && read.0.priority == Priority.same_day && read.0.window == window(600, 840)
}

test "a request with a tariff and no show prints everything" {
    let words = ["tariff", "300", "400", "500", "600", "10", "250", "depot", "5", "5"]
    let request = try parse_request(words)
    request.tariff.value.central == 300 && request.tariff.value.minimum == 250 && request.shows == ["all"] && request.depot == point(5, 5)
}

test "request errors: no depot, a bad show and a falling tariff" {
    let none: List<Text> = []
    let no_depot = try parse_request(none) recover {
        r: Request => false
        no_depot => true
        InputError => false
    }
    let bad_show = try parse_request(["depot", "1", "1", "show", "everything"]) recover {
        r: Request => false
        bad_word(position, text) => position == 5 && text == "everything"
        InputError => false
    }
    let falling = try parse_request(["tariff", "500", "400"]) recover {
        r: Request => false
        out_of_range(position, text) => position == 3 && text == "400"
        InputError => false
    }
    no_depot && bad_show && falling
}

test "explanations of errors" {
    explain_input(InputError.missing_value(4)) == "word 4 is missing" && explain_input(InputError.no_depot) == "the depot is not given" && explain_parcels(ParcelError.empty_order("o1")) == "order o1 has no parcels"
}

test "load order reverses delivery order, including the trivial cases" {
    let none: List<Parcel> = []
    let parcels = [plain("a", 0, 0), plain("b", 0, 0), plain("c", 0, 0), plain("d", 0, 0)]
    load_order(none) == none && parcel_ids(load_order([plain("a", 0, 0)])) == ["a"] && parcel_ids(load_order(parcels)) == ["d", "c", "b", "a"]
}
