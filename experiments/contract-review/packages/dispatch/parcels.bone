module dispatch.parcels

use dispatch.geo.Point
use dispatch.time.Window
use dispatch.time.larger

/// A parcel's weight in grams: at least 1 gram and at most 40 kilograms.
public type Grams = refined Int64 where self > 0 && self <= 40000

/// A parcel's volume in liters: at least 1 and at most 300.
public type Liters = refined Int64 where self > 0 && self <= 300

/// How fast a parcel must arrive. Same-day parcels must be delivered on the
/// day they are booked, express ones first among the rest.
public enum Priority {
    standard,
    express,
    same_day,
}

/// One parcel to deliver.
public record Parcel {
    id: Text,
    order: Text,
    weight: Grams,
    volume: Liters,
    priority: Priority,
    destination: Point,
    window: Window,
    fragile: Bool,
    signature: Bool,
}

/// A customer's order: one or more parcels booked together.
public record Order {
    id: Text,
    customer: Text,
    parcels: List<Parcel>,
}

/// Why parcels or orders are not acceptable.
public enum ParcelError {
    duplicate_parcel(id: Text),
    duplicate_order(id: Text),
    empty_order(id: Text),
    wrong_order(parcel: Text, order: Text),
    unknown_parcel(id: Text),
    too_late_for_same_day(id: Text),
    too_many_parcels(id: Text),
}

/// The grams per liter at which a parcel is charged by volume instead of
/// weight: a liter counts as 200 grams.
public function grams_per_liter() -> Int64
effects { pure }
ensures { result > 0 }
{
    return 200
}

/// The weight a parcel is charged and sorted by: its weight, or its volume
/// at 200 grams a liter when that is more.
public function chargeable_grams(parcel: Parcel) -> Int64
effects { pure }
ensures {
    result >= parcel.weight.value
    result >= parcel.volume.value * grams_per_liter()
    result == parcel.weight.value || result == parcel.volume.value * grams_per_liter()
}
{
    return larger(parcel.weight.value, parcel.volume.value * grams_per_liter())
}

/// The rank of a priority, most urgent highest.
public function priority_rank(priority: Priority) -> Int64
effects { pure }
ensures { result >= 0 && result <= 2 }
{
    return match priority {
        standard => 0
        express => 1
        same_day => 2
    }
}

/// The name of a priority as it is written in commands and reports.
public function priority_name(priority: Priority) -> Text
effects { pure }
{
    return match priority {
        standard => "standard"
        express => "express"
        same_day => "same-day"
    }
}

/// The priority with the given name, or none.
public function priority_named(name: Text) -> Option<Priority>
effects { pure }
ensures {
    match result {
        some(priority) => priority_name(priority) == name
        none => true
    }
}
{
    if name == "standard" {
        return Option.some(Priority.standard)
    }
    if name == "express" {
        return Option.some(Priority.express)
    }
    if name == "same-day" {
        return Option.some(Priority.same_day)
    }
    return Option.none
}

/// The minutes a driver spends at the door with a parcel: two to hand it
/// over, three more to collect a signature, one more for a fragile parcel.
public function handling_minutes(parcel: Parcel) -> Int64
effects { pure }
ensures { result >= 2 && result <= 6 }
{
    var minutes = 2
    if parcel.signature {
        minutes += 3
    }
    if parcel.fragile {
        minutes += 1
    }
    return minutes
}

/// The total weight of parcels in grams.
public function total_grams(parcels: List<Parcel>) -> Int64
effects { pure }
ensures { result == sum p in parcels { p.weight.value } }
{
    var total = 0
    for parcel in parcels {
        total += parcel.weight.value
    }
    return total
}

/// Whether first should be delivered before second: higher priority
/// first, then the window that closes earlier, then the smaller id.
public function more_urgent(first: Parcel, second: Parcel) -> Bool
effects { pure }
{
    let first_rank = priority_rank(first.priority)
    let second_rank = priority_rank(second.priority)
    if first_rank != second_rank {
        return first_rank > second_rank
    }
    if first.window.value.end != second.window.value.end {
        return first.window.value.end < second.window.value.end
    }
    return first.id < second.id
}

/// parcels, most urgent first.
public function by_urgency(parcels: List<Parcel>) -> List<Parcel>
effects { pure }
ensures {
    length(result) == length(parcels)
    all i in 1 .. length(result) { priority_rank(result[i - 1].priority) >= priority_rank(result[i].priority) }
}
{
    var sorted: List<Parcel> = []
    for parcel in parcels {
        var placed: List<Parcel> = []
        var inserted = false
        for other in sorted {
            if !inserted && more_urgent(parcel, other) {
                placed += [parcel]
                inserted = true
            }
            placed += [other]
        }
        if !inserted {
            placed += [parcel]
        }
        sorted = placed
    }
    return sorted
}

/// The parcel with id.
public function find_parcel(parcels: List<Parcel>, id: Text) -> Parcel
effects { fails<ParcelError> }
ensures { result.id == id }
fails { ParcelError.unknown_parcel(id) when all p in parcels { p.id != id } }
{
    for parcel in parcels {
        if parcel.id == id {
            return parcel
        }
    }
    fail ParcelError.unknown_parcel(id)
}

/// The ids of parcels, in order.
public function parcel_ids(parcels: List<Parcel>) -> List<Text>
effects { pure }
ensures {
    length(result) == length(parcels)
    all i in 0 .. length(result) { result[i] == parcels[i].id }
}
{
    var ids: List<Text> = []
    for parcel in parcels {
        ids += [parcel.id]
    }
    return ids
}

/// The minute after which a same-day parcel can no longer be accepted: its
/// window must open no earlier than two hours after booking and close no
/// later than 21:00.
public function same_day_latest_end() -> Int64
effects { pure }
{
    return 1260
}

/// The most parcels one order may hold.
public function max_parcels_per_order() -> Int64
effects { pure }
ensures { result > 0 }
{
    return 40
}

/// Checks a list of orders: order ids and parcel ids are unique, every
/// order has a parcel and no more than the most an order may hold, every
/// parcel names its own order, and a same-day
/// parcel booked at booked_at has a window that opens at least two hours
/// later and closes by 21:00.
public function validate_orders(orders: List<Order>, booked_at: Int64) -> ()
effects { fails<ParcelError> }
requires { booked_at >= 0 && booked_at <= 1440 }
fails {
    duplicate_parcel(_)
    duplicate_order(_)
    empty_order(_)
    wrong_order(_, _)
    too_late_for_same_day(_)
    too_many_parcels(_)
}
{
    var order_ids: List<Text> = []
    var parcel_ids_seen: List<Text> = []
    for order in orders {
        if any seen in order_ids { seen == order.id } {
            fail ParcelError.duplicate_order(order.id)
        }
        order_ids += [order.id]
        if length(order.parcels) == 0 {
            fail ParcelError.empty_order(order.id)
        }
        if length(order.parcels) > max_parcels_per_order() {
            fail ParcelError.too_many_parcels(order.id)
        }
        for parcel in order.parcels {
            if any seen in parcel_ids_seen { seen == parcel.id } {
                fail ParcelError.duplicate_parcel(parcel.id)
            }
            parcel_ids_seen += [parcel.id]
            if parcel.order != order.id {
                fail ParcelError.wrong_order(parcel.id, order.id)
            }
            if parcel.priority == Priority.same_day {
                let opens_too_soon = parcel.window.value.start < booked_at + 120
                let closes_too_late = parcel.window.value.end > same_day_latest_end()
                if opens_too_soon || closes_too_late {
                    fail ParcelError.too_late_for_same_day(parcel.id)
                }
            }
        }
    }
}
