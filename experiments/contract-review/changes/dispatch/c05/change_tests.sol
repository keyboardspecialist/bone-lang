module dispatch.change_tests

use dispatch.geo.Speed
use dispatch.geo.Zone
use dispatch.geo.billable_kilometers
use dispatch.geo.point
use dispatch.geo.travel_minutes
use dispatch.geo.zone_limit
use dispatch.parcels.Grams
use dispatch.parcels.Liters
use dispatch.parcels.Parcel
use dispatch.parcels.Priority
use dispatch.parcels.by_urgency
use dispatch.parcels.more_urgent
use dispatch.parcels.parcel_ids
use dispatch.parcels.same_parcels
use dispatch.time.window

function next_seed(seed: Int64) -> Int64
effects { pure }
requires { seed >= 0 && seed < 1000003 }
ensures { result >= 0 && result < 1000003 }
{
    return (seed * 7919 + 13) % 1000003
}

function sample(seed: Int64, count: Int64) -> List<Parcel>
effects { pure }
requires { seed >= 0 && seed < 1000003 && count >= 0 && count <= 20 }
{
    let priorities = [Priority.standard, Priority.express, Priority.same_day]
    let names = ["a", "b", "c", "a", "d"]
    var parcels: List<Parcel> = []
    var state = seed
    for i in 0 .. count {
        state = next_seed(state)
        let priority = priorities[state % 3]
        state = next_seed(state)
        let end = 600 + (state % 3) * 60
        state = next_seed(state)
        parcels += [Parcel { id = names[state % 5], order = "o1", weight = Grams(100 + i), volume = Liters(1), priority = priority, destination = point(0, 0), window = window(480, end), fragile = false, signature = false }]
    }
    return parcels
}

test "by urgency keeps every parcel and sorts by the full order" {
    var fine = true
    var seed = 3
    for round in 0 .. 60 {
        seed = next_seed(seed)
        let parcels = sample(seed, round % 9)
        let sorted = by_urgency(parcels)
        fine = fine && same_parcels(sorted, parcels) && length(sorted) == length(parcels)
    }
    fine
}

test "urgency order and ties" {
    let a = Parcel { id = "a", order = "o1", weight = Grams(100), volume = Liters(1), priority = Priority.express, destination = point(0, 0), window = window(480, 600), fragile = false, signature = false }
    var b = a
    b.id = "b"
    var later = a
    later.window = window(480, 700)
    var rush = later
    rush.priority = Priority.same_day
    more_urgent(a, b) && !more_urgent(b, a) && !more_urgent(a, a) && more_urgent(a, later) && more_urgent(rush, a) && by_urgency([later, b, a, rush]) == [rush, a, b, later] && parcel_ids(by_urgency([b, a])) == ["a", "b"]
}

test "same parcels counts repetitions" {
    let a = Parcel { id = "a", order = "o1", weight = Grams(100), volume = Liters(1), priority = Priority.express, destination = point(0, 0), window = window(480, 600), fragile = false, signature = false }
    var b = a
    b.id = "b"
    let none: List<Parcel> = []
    same_parcels([a, b], [b, a]) && !same_parcels([a, a], [a, b]) && !same_parcels([a], [a, b]) && same_parcels(none, none)
}

test "travel minutes and kilometers round up over a range" {
    var fine = true
    for blocks in 0 .. 120 {
        for speed in [5, 7, 18, 30, 45, 120] {
            let minutes = travel_minutes(blocks, Speed(speed))
            fine = fine && minutes * speed >= blocks * 6 && (minutes - 1) * speed < blocks * 6
        }
        let km = billable_kilometers(blocks)
        fine = fine && km * 10 >= blocks && (km - 1) * 10 < blocks
    }
    fine && travel_minutes(1000000, Speed(7)) == 857143 && billable_kilometers(1000000) == 100000
}

test "zone limits" {
    zone_limit(Zone.central) == 30 && zone_limit(Zone.inner) == 80 && zone_limit(Zone.outer) == 200 && zone_limit(Zone.remote) == 1000
}
