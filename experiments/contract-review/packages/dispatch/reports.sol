module dispatch.reports

use dispatch.fleet.Vehicle
use dispatch.fleet.kind_name
use dispatch.geo.format_blocks
use dispatch.geo.zone_name
use dispatch.loading.fill_percent
use dispatch.loading.load_of
use dispatch.loading.load_order
use dispatch.loading.within_capacity
use dispatch.parcels.Parcel
use dispatch.parcels.ParcelError
use dispatch.parcels.find_parcel
use dispatch.parcels.parcel_ids
use dispatch.pricing.Quote
use dispatch.pricing.format_money
use dispatch.pricing.revenue
use dispatch.schedule.DayPlan
use dispatch.schedule.Timeline
use dispatch.schedule.VehicleRoute
use dispatch.schedule.day_cost
use dispatch.schedule.on_time_count
use dispatch.schedule.total_late
use dispatch.schedule.total_wait
use dispatch.time.format_clock
use dispatch.time.format_duration
use dispatch.time.format_window
use dispatch.time.round_div
use dispatch.tracking.History
use dispatch.tracking.status_counts

/// text followed by spaces up to width characters; text at least as long
/// is left as it is.
public function pad_right(text: Text, width: Int64) -> Text
effects { pure }
requires { width >= 0 && width <= 200 }
ensures { length(result) >= width && length(result) >= length(text) }
{
    var padded = text
    var missing = width - length(text)
    while missing > 0 decreases { missing } {
        padded += " "
        missing -= 1
    }
    return padded
}

/// text preceded by spaces up to width characters.
public function pad_left(text: Text, width: Int64) -> Text
effects { pure }
requires { width >= 0 && width <= 200 }
ensures { length(result) >= width }
{
    var padding = ""
    var missing = width - length(text)
    while missing > 0 decreases { missing } {
        padding += " "
        missing -= 1
    }
    return padding + text
}

/// words joined by single spaces.
public function join_words(words: List<Text>) -> Text
effects { pure }
{
    var joined = ""
    for index in 0 .. length(words) {
        if index > 0 {
            joined += " "
        }
        joined += words[index]
    }
    return joined
}

/// part as a whole percentage of whole, rounded to the nearest; 100 when
/// whole is 0.
public function share_percent(part: Int64, whole: Int64) -> Int64
effects { pure }
requires { part >= 0 && part <= whole && whole <= 1000000000 }
ensures { result >= 0 && result <= 100 }
{
    if whole == 0 {
        return 100
    }
    return round_div(part * 100, whole)
}

/// The flags of a parcel as they are printed, such as ` fragile
/// signature`, each with a leading space; empty when it has none.
function flags(parcel: Parcel) -> Text
effects { pure }
{
    var text = ""
    if parcel.fragile {
        text += " fragile"
    }
    if parcel.signature {
        text += " signature"
    }
    return text
}

/// One manifest line for the visit at position index (counted from 1).
function visit_line(index: Int64, plan: Timeline, parcels: List<Parcel>) -> Text
effects { pure }
requires { index >= 1 && index <= length(plan.value.visits) }
{
    let visit = plan.value.visits[index - 1]
    var line = pad_left(to_text(index), 2) + ". " + pad_right(visit.value.parcel, 8)
    line += " arrive " + format_clock(visit.value.arrival) + " start " + format_clock(visit.value.start)
    if visit.value.wait > 0 {
        line += " wait " + format_duration(visit.value.wait)
    }
    if visit.value.late > 0 {
        line += " LATE " + format_duration(visit.value.late)
    }
    let parcel = try find_parcel(parcels, visit.value.parcel) recover {
        found: Parcel => Option.some(found)
        other: ParcelError => Option.none
    }
    match parcel {
        some(p) => {
            line += " window " + format_window(p.window) + flags(p)
        }
        none => {}
    }
    return line
}

/// The manifest for the driver of vehicle on route: a heading, the times
/// of the day, the order to load the parcels, one line per stop and the
/// break. parcels are the parcels the route delivers.
public function manifest(vehicle: Vehicle, route: VehicleRoute, parcels: List<Parcel>) -> List<Text>
effects { pure }
requires { route.value.vehicle == vehicle.value.id && length(route.value.timeline.value.visits) == length(route.value.stops) }
ensures { length(result) == length(route.value.stops) + 4 }
{
    let plan = route.value.timeline
    var lines = ["manifest " + vehicle.value.id + " (" + kind_name(vehicle.value.kind) + ")"]
    lines += ["depart " + format_clock(plan.value.depart) + " back " + format_clock(plan.value.back) + " distance " + format_blocks(route.value.blocks) + " cost " + format_money(route.value.cost)]
    var delivery: List<Parcel> = []
    for stop in route.value.stops {
        for parcel in parcels {
            if parcel.id == stop.parcel {
                delivery += [parcel]
            }
        }
    }
    lines += ["load order: " + join_words(parcel_ids(load_order(delivery)))]
    for index in 1 .. length(plan.value.visits) + 1 {
        lines += [visit_line(index, plan, parcels)]
    }
    let pause = match plan.value.break_start {
        some(at) => "break " + format_clock(at) + " for " + format_duration(plan.value.break_minutes)
        none => if plan.value.break_minutes > 0 { "break " + format_duration(plan.value.break_minutes) + " after return" } else { "no break needed" }
    }
    lines += [pause]
    return lines
}

/// One summary line for a vehicle's route: its stops, distance, how full
/// it left, how many stops were on time, and its cost.
function route_line(route: VehicleRoute, plan: DayPlan, fleet: List<Vehicle>) -> Text
effects { pure }
{
    var line = pad_right(route.value.vehicle, 8) + " stops " + to_text(length(route.value.stops)) + " " + format_blocks(route.value.blocks)
    match load_of(plan.assignment, route.value.vehicle) {
        some(load) => {
            for vehicle in fleet {
                if vehicle.value.id == route.value.vehicle && within_capacity(load, vehicle) {
                    line += " full " + to_text(fill_percent(load, vehicle)) + "%"
                }
            }
        }
        none => {}
    }
    let on_time = on_time_count(route.value.timeline)
    line += " on time " + to_text(on_time) + "/" + to_text(length(route.value.timeline.value.visits))
    if total_wait(route.value.timeline) > 0 {
        line += " waiting " + format_duration(total_wait(route.value.timeline))
    }
    return line + " cost " + format_money(route.value.cost)
}

/// The summary of a planned day: a line per route, the parcels no vehicle
/// could take, the share delivered on time, revenue, running cost and
/// margin, and the parcels by status.
public function day_summary(plan: DayPlan, fleet: List<Vehicle>, quotes: List<Quote>, history: History) -> List<Text>
effects { pure }
ensures { length(result) >= length(plan.routes) + 4 }
{
    let noun = if length(plan.routes) == 1 { " route" } else { " routes" }
    var lines = ["day summary: " + to_text(length(plan.routes)) + noun]
    var stops = 0
    var on_time = 0
    for route in plan.routes {
        lines += [route_line(route, plan, fleet)]
        stops += length(route.value.timeline.value.visits)
        on_time += on_time_count(route.value.timeline)
    }
    if length(plan.assignment.unassigned) > 0 {
        lines += ["unassigned: " + join_words(parcel_ids(plan.assignment.unassigned))]
    } else {
        lines += ["unassigned: none"]
    }
    let late_minutes = sum route in plan.routes { total_late(route.value.timeline) }
    var timing = "on time " + to_text(share_percent(on_time, stops)) + "%"
    if late_minutes > 0 {
        timing += " (" + format_duration(late_minutes) + " late in all)"
    }
    lines += [timing]
    let income = revenue(quotes)
    let cost = day_cost(plan)
    lines += ["revenue " + format_money(income) + " cost " + format_money(cost) + " margin " + format_money(income - cost)]
    let counts = status_counts(history)
    if length(counts) > 0 {
        var status_line = "status:"
        for (name, n) in counts {
            status_line += " " + name + " " + to_text(n)
        }
        lines += [status_line]
    }
    return lines
}

/// The quote for an order as lines: one per parcel with its zone and fee,
/// then the subtotal, discount, fuel and total.
public function quote_lines(price: Quote) -> List<Text>
effects { pure }
ensures { length(result) == length(price.value.lines) + 2 }
{
    var lines = ["quote " + price.value.order]
    for line in price.value.lines {
        var text = "  " + pad_right(line.parcel, 8) + " " + pad_right(zone_name(line.zone), 7) + " " + pad_left(format_money(line.total), 8)
        if line.priority > 0 {
            text += " incl. priority " + format_money(line.priority)
        }
        lines += [text]
    }
    var tail = "  subtotal " + format_money(price.value.subtotal)
    if price.value.discount > 0 {
        tail += " discount -" + format_money(price.value.discount)
    }
    tail += " fuel " + format_money(price.value.fuel) + " total " + format_money(price.value.total)
    lines += [tail]
    return lines
}
