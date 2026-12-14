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
use dispatch.pricing.Quote
use dispatch.pricing.RawQuote
use dispatch.reports.day_summary
use dispatch.reports.pad_left
use dispatch.reports.pad_right
use dispatch.schedule.plan_day
use dispatch.time.Minute
use dispatch.time.window
use dispatch.tracking.History
use dispatch.tracking.Status
use dispatch.tracking.TrackingError
use dispatch.tracking.advance
use dispatch.tracking.empty_history
use dispatch.tracking.register

function item(id: Text, x: Int64, y: Int64, grams: Int64, from: Int64, to: Int64) -> Parcel
effects { pure }
requires { grams > 0 && grams <= 40000 && from >= 0 && from < to && to <= 1440 && x >= 0 && x <= 500 && y >= 0 && y <= 500 }
{
    return Parcel { id = id, order = "o1", weight = Grams(grams), volume = Liters(2), priority = Priority.standard, destination = point(x, y), window = window(from, to), fragile = false, signature = false }
}

function rig(id: Text, kilograms: Int64) -> Vehicle
effects { pure }
requires { kilograms > 0 && kilograms <= 3000 }
{
    return Vehicle(RawVehicle { id = id, kind = Kind.van, max_grams = kilograms * 1000, max_liters = 100, speed = Speed(30), cents_per_km = 35, cents_per_hour = 1500, shift = window(480, 1020) })
}

function statuses() -> History
effects { fails<TrackingError> }
{
    var history = empty_history()
    try register(history, "a", Minute(420))
    try register(history, "b", Minute(420))
    try register(history, "c", Minute(420))
    try advance(history, "a", Status.loaded, Minute(470), "")
    try advance(history, "a", Status.out_for_delivery, Minute(480), "")
    try advance(history, "a", Status.delivered, Minute(500), "")
    try advance(history, "b", Status.loaded, Minute(470), "")
    return history
}

test "padding to a width, shorter, equal and longer texts" {
    pad_left("", 0) == "" && pad_left("ab", 2) == "ab" && pad_left("ab", 5) == "   ab" && pad_left("abcdef", 2) == "abcdef" && pad_right("ab", 2) == "ab" && pad_right("ab", 5) == "ab   " && pad_right("", 0) == ""
}

test "a day summary over two routes with waiting, lateness, unassigned parcels and statuses" {
    let fleet = [rig("big", 10), rig("small", 5)]
    let parcels = [item("a", 130, 100, 6000, 480, 485), item("b", 100, 130, 4000, 600, 700), item("c", 160, 100, 3000, 480, 900), item("z", 0, 0, 40000, 480, 900)]
    let plan = plan_day(point(100, 100), fleet, parcels)
    let quote = Quote(RawQuote { order = "o1", lines = [], subtotal = 0, discount = 0, fuel = 0, total = 2500 })
    let history = try statuses()
    let lines = day_summary(plan, fleet, [quote], history)
    lines == ["day summary: 2 routes", "big      stops 2 12.0 km full 100% on time 1/2 waiting 1h40 cost 36.20", "small    stops 1 12.0 km full 60% on time 1/1 cost 10.70", "unassigned: z", "on time 67% (2m late in all)", "revenue 25.00 cost 46.90 margin -21.90", "status: created 1 loaded 1 delivered 1"]
}

test "a day summary with no routes" {
    let none: List<Parcel> = []
    let fleet = [rig("v", 10)]
    let plan = plan_day(point(100, 100), fleet, none)
    let quotes: List<Quote> = []
    day_summary(plan, fleet, quotes, empty_history()) == ["day summary: 0 routes", "unassigned: none", "on time 100%", "revenue 0.00 cost 0.00 margin 0.00"]
}
