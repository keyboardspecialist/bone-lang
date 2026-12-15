module dispatch.cli

use dispatch.fleet.FleetError
use dispatch.fleet.RawVehicle
use dispatch.fleet.Vehicle
use dispatch.fleet.kind_named
use dispatch.fleet.validate_fleet
use dispatch.geo.Point
use dispatch.geo.Speed
use dispatch.geo.point
use dispatch.parcels.Grams
use dispatch.parcels.Liters
use dispatch.parcels.Order
use dispatch.parcels.Parcel
use dispatch.parcels.ParcelError
use dispatch.parcels.priority_named
use dispatch.parcels.validate_orders
use dispatch.pricing.PricingError
use dispatch.pricing.Quote
use dispatch.pricing.RawTariff
use dispatch.pricing.Tariff
use dispatch.pricing.quote
use dispatch.pricing.standard_tariff
use dispatch.reports.day_summary
use dispatch.reports.manifest
use dispatch.reports.quote_lines
use dispatch.schedule.DayPlan
use dispatch.schedule.plan_day
use dispatch.time.Minute
use dispatch.time.TimeError
use dispatch.time.Window
use dispatch.time.checked_window
use dispatch.time.parse_clock
use dispatch.tracking.History
use dispatch.tracking.Status
use dispatch.tracking.TrackingError
use dispatch.tracking.advance
use dispatch.tracking.empty_history
use dispatch.tracking.register

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Arguments {
    function count() -> Int64 effects { process.arguments.count<Self> }
    function get(index: Int64) -> Option<Text> effects { process.arguments.get<Self> }
}

capability Configuration {
    function read(key: Text) -> Option<Text> effects { configuration.read<Self> }
}

/// Why the words of a request do not describe a day. Positions count words
/// from 1.
public enum InputError {
    missing_value(position: Int64),
    bad_number(position: Int64, text: Text),
    bad_word(position: Int64, text: Text),
    bad_time(position: Int64, text: Text),
    out_of_range(position: Int64, text: Text),
    parcel_without_order(position: Int64),
    no_depot,
}

/// A day to plan as the words describe it: the depot, the tariff, the
/// fleet, the orders and which reports to show.
public record Request {
    depot: Point,
    tariff: Tariff,
    fleet: List<Vehicle>,
    orders: List<Order>,
    shows: List<Text>,
}

/// The word at index, or a missing value.
function word_at(words: List<Text>, index: Int64) -> Text
effects { fails<InputError> }
requires { index >= 0 && index <= 1000000 }
{
    return match get(words, index) {
        some(word) => word
        none => {
            fail InputError.missing_value(index + 1)
        }
    }
}

/// The whole number at index, which must lie between low and high.
function number_at(words: List<Text>, index: Int64, low: Int64, high: Int64) -> Int64
effects { fails<InputError> }
requires { index >= 0 && index <= 1000000 }
{
    let word = try word_at(words, index)
    let value = match to_int(word) {
        some(n) => n
        none => {
            fail InputError.bad_number(index + 1, word)
        }
    }
    if value < low || value > high {
        fail InputError.out_of_range(index + 1, word)
    }
    return value
}

/// The clock time at index, as minutes after midnight.
function clock_at(words: List<Text>, index: Int64) -> Int64
effects { fails<InputError> }
requires { index >= 0 && index <= 1000000 }
{
    let word = try word_at(words, index)
    return try parse_clock(word) recover {
        minute: Int64 => minute
        other: TimeError => {
            fail InputError.bad_time(index + 1, word)
        }
    }
}

/// Reads `vehicle ID KIND KG LITERS SPEED FROM TO CENTS_PER_KM
/// CENTS_PER_HOUR` starting at the word after `vehicle`.
public function parse_vehicle(words: List<Text>, index: Int64) -> Vehicle
effects { fails<InputError> }
requires { index >= 0 && index <= 1000000 }
ensures { result.value.id == words[index] }
{
    let id = try word_at(words, index)
    let kind_word = try word_at(words, index + 1)
    let kind = match kind_named(kind_word) {
        some(k) => k
        none => {
            fail InputError.bad_word(index + 2, kind_word)
        }
    }
    let kilograms = try number_at(words, index + 2, 1, 3000)
    let liters = try number_at(words, index + 3, 1, 20000)
    let speed = try number_at(words, index + 4, 5, 120)
    let from = try clock_at(words, index + 5)
    let to = try clock_at(words, index + 6)
    let shift = try checked_window(from, to) recover {
        w: Window => w
        other: TimeError => {
            fail InputError.bad_time(index + 7, words[index + 6])
        }
    }
    let per_km = try number_at(words, index + 7, 0, 1000)
    let per_hour = try number_at(words, index + 8, 0, 10000)
    let raw = RawVehicle { id = id, kind = kind, max_grams = kilograms * 1000, max_liters = liters, speed = Speed(speed), cents_per_km = per_km, cents_per_hour = per_hour, shift = shift }
    return try Vehicle(raw) recover {
        v: Vehicle => v
        other: FleetError => {
            fail InputError.bad_word(index + 1, id)
        }
    }
}

/// Reads `parcel ID X Y GRAMS LITERS PRIORITY FROM TO [fragile]
/// [signature]` starting at the word after `parcel`, for order, and
/// returns the parcel and the index of the first word after it.
public function parse_parcel(words: List<Text>, index: Int64, order: Text) -> (Parcel, Int64)
effects { fails<InputError> }
requires { index >= 0 && index <= 1000000 }
ensures {
    result.0.order == order
    result.1 >= index + 8
}
{
    let id = try word_at(words, index)
    let x = try number_at(words, index + 1, 0, 500)
    let y = try number_at(words, index + 2, 0, 500)
    let grams = try number_at(words, index + 3, 1, 40000)
    let liters = try number_at(words, index + 4, 1, 300)
    let priority_word = try word_at(words, index + 5)
    let priority = match priority_named(priority_word) {
        some(p) => p
        none => {
            fail InputError.bad_word(index + 6, priority_word)
        }
    }
    let from = try clock_at(words, index + 6)
    let to = try clock_at(words, index + 7)
    let window = try checked_window(from, to) recover {
        w: Window => w
        other: TimeError => {
            fail InputError.bad_time(index + 8, words[index + 7])
        }
    }
    var next = index + 8
    var fragile = false
    var signature = false
    var reading = true
    while reading && next < length(words) decreases { length(words) - next } {
        if words[next] == "fragile" {
            fragile = true
            next += 1
        } else if words[next] == "signature" {
            signature = true
            next += 1
        } else {
            reading = false
        }
    }
    let parcel = Parcel { id = id, order = order, weight = Grams(grams), volume = Liters(liters), priority = priority, destination = point(x, y), window = window, fragile = fragile, signature = signature }
    return (parcel, next)
}

/// Reads a request: `depot X Y`, an optional `tariff CENTRAL INNER OUTER
/// REMOTE FUEL MINIMUM`, any number of `vehicle ...`, `order ID CUSTOMER`
/// each followed by its `parcel ...` lines, and `show WHAT` for each
/// report to print (`quotes`, `manifests`, `summary` or `all`).
public function parse_request(words: List<Text>) -> Request
effects { fails<InputError> }
ensures { length(result.shows) > 0 }
{
    var depot: Option<Point> = Option.none
    var tariff = standard_tariff()
    var fleet: List<Vehicle> = []
    var orders: List<Order> = []
    var shows: List<Text> = []
    var index = 0
    while index < length(words) decreases { length(words) - index } {
        let word = words[index]
        if word == "depot" {
            let x = try number_at(words, index + 1, 0, 500)
            let y = try number_at(words, index + 2, 0, 500)
            depot = Option.some(point(x, y))
            index += 3
        } else if word == "tariff" {
            let central = try number_at(words, index + 1, 1, 100000)
            let inner = try number_at(words, index + 2, central, 100000)
            let outer = try number_at(words, index + 3, inner, 100000)
            let remote = try number_at(words, index + 4, outer, 100000)
            let fuel = try number_at(words, index + 5, 0, 50)
            let minimum = try number_at(words, index + 6, 0, 100000)
            if minimum % 5 != 0 {
                fail InputError.out_of_range(index + 7, words[index + 6])
            }
            tariff = Tariff(RawTariff { central = central, inner = inner, outer = outer, remote = remote, fuel_percent = fuel, minimum = minimum })
            index += 7
        } else if word == "vehicle" {
            fleet += [try parse_vehicle(words, index + 1)]
            index += 10
        } else if word == "order" {
            let id = try word_at(words, index + 1)
            let customer = try word_at(words, index + 2)
            orders += [Order { id = id, customer = customer, parcels = [] }]
            index += 3
        } else if word == "parcel" {
            if length(orders) == 0 {
                fail InputError.parcel_without_order(index + 1)
            }
            let last = length(orders) - 1
            let read = try parse_parcel(words, index + 1, orders[last].id)
            orders[last].parcels += [read.0]
            index = read.1
        } else if word == "show" {
            let what = try word_at(words, index + 1)
            if what != "quotes" && what != "manifests" && what != "summary" && what != "all" {
                fail InputError.bad_word(index + 2, what)
            }
            shows += [what]
            index += 2
        } else {
            fail InputError.bad_word(index + 1, word)
        }
    }
    let place = match depot {
        some(p) => p
        none => {
            fail InputError.no_depot
        }
    }
    if length(shows) == 0 {
        shows = ["all"]
    }
    return Request { depot = place, tariff = tariff, fleet = fleet, orders = orders, shows = shows }
}

/// What to print for an input error.
public function explain_input(error: InputError) -> Text
effects { pure }
{
    return match error {
        missing_value(position) => "word " + to_text(position) + " is missing"
        bad_number(position, text) => "word " + to_text(position) + " should be a number, not " + text
        bad_word(position, text) => "word " + to_text(position) + " is not understood: " + text
        bad_time(position, text) => "word " + to_text(position) + " is not a time or ends a window too early: " + text
        out_of_range(position, text) => "word " + to_text(position) + " is out of range: " + text
        parcel_without_order(position) => "word " + to_text(position) + ": a parcel must follow an order"
        no_depot => "the depot is not given"
    }
}

/// What to print for an invalid order.
public function explain_parcels(error: ParcelError) -> Text
effects { pure }
{
    return match error {
        duplicate_parcel(id) => "parcel " + id + " appears twice"
        duplicate_order(id) => "order " + id + " appears twice"
        empty_order(id) => "order " + id + " has no parcels"
        wrong_order(parcel, order) => "parcel " + parcel + " is not part of order " + order
        unknown_parcel(id) => "parcel " + id + " is unknown"
        too_late_for_same_day(id) => "parcel " + id + " is booked too late for same-day delivery"
        too_many_parcels(id) => "order " + id + " has more parcels than one order may hold"
    }
}

/// Whether the reports to show include what.
function showing(shows: List<Text>, what: Text) -> Bool
effects { pure }
{
    return any s in shows { s == what || s == "all" }
}

/// The tracking history after planning: every parcel created at booked,
/// and those on a route loaded at their vehicle's departure.
function tracked(plan: DayPlan, request: Request, booked: Minute) -> History
effects { fails<TrackingError> }
{
    var history = empty_history()
    for order in request.orders {
        for parcel in order.parcels {
            try register(history, parcel.id, booked)
        }
    }
    for route in plan.routes {
        let at = if route.value.timeline.value.depart > booked.value { route.value.timeline.value.depart } else { booked.value }
        for stop in route.value.stops {
            try advance(history, stop.parcel, Status.loaded, Minute(at), route.value.vehicle)
        }
    }
    return history
}

/// Plans the day the arguments describe and prints the reports asked for.
/// The minute orders were booked comes from the configuration key
/// `booked` as a clock time, 07:00 when it is not set. Returns 0, or 2
/// when the request cannot be read or is not valid.
@entry
public function launch(console: capability Console, arguments: capability Arguments, configuration: capability Configuration) -> Int64
effects {
    console.write<console>
    process.arguments.count<arguments>
    process.arguments.get<arguments>
    configuration.read<configuration>
}
{
    var words: List<Text> = []
    for index in 0 .. arguments.count() {
        match arguments.get(index) {
            some(text) => { words += [text] }
            none => {}
        }
    }
    var booked = 420
    match configuration.read("booked") {
        some(text) => {
            booked = try parse_clock(text) recover {
                minute: Int64 => minute
                other: TimeError => {
                    console.write("error: booked is not a clock time: " + text + "\n")
                    return 2
                }
            }
        }
        none => {}
    }
    let request = try parse_request(words) recover {
        r: Request => r
        error: InputError => {
            console.write("error: " + explain_input(error) + "\n")
            return 2
        }
    }
    try validate_fleet(request.fleet) recover {
        () => {}
        empty_fleet => {
            console.write("error: no vehicle is given\n")
            return 2
        }
        duplicate_vehicle(id) => {
            console.write("error: vehicle " + id + " appears twice\n")
            return 2
        }
        other: FleetError => {
            console.write("error: the fleet is not valid\n")
            return 2
        }
    }
    try validate_orders(request.orders, booked) recover {
        () => {}
        error: ParcelError => {
            console.write("error: " + explain_parcels(error) + "\n")
            return 2
        }
    }
    var parcels: List<Parcel> = []
    var quotes: List<Quote> = []
    for order in request.orders {
        parcels += order.parcels
        quotes += [try quote(request.tariff, request.depot, order) recover {
                q: Quote => q
                other: PricingError => {
                    console.write("error: order " + order.id + " cannot be priced\n")
                    return 2
                }
            }]
    }
    let plan = plan_day(request.depot, request.fleet, parcels)
    if showing(request.shows, "quotes") {
        for q in quotes {
            for line in quote_lines(q) {
                console.write(line + "\n")
            }
        }
    }
    if showing(request.shows, "manifests") {
        for route in plan.routes {
            for vehicle in request.fleet {
                if vehicle.value.id == route.value.vehicle {
                    for line in manifest(vehicle, route, parcels) {
                        console.write(line + "\n")
                    }
                }
            }
        }
    }
    if showing(request.shows, "summary") {
        let history = try tracked(plan, request, Minute(booked)) recover {
            h: History => h
            other: TrackingError => {
                console.write("error: tracking could not be set up\n")
                return 2
            }
        }
        for line in day_summary(plan, request.fleet, quotes, history) {
            console.write(line + "\n")
        }
    }
    return 0
}
