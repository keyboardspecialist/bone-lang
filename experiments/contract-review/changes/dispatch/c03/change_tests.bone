module dispatch.change_tests

use dispatch.geo.Point
use dispatch.geo.distance
use dispatch.geo.point
use dispatch.routing.Stop
use dispatch.routing.best_insertion
use dispatch.routing.by_closing_window
use dispatch.routing.cheapest_insertion
use dispatch.routing.insert_at
use dispatch.routing.nearest_neighbor
use dispatch.routing.route_ids
use dispatch.time.Duration
use dispatch.time.window

// The bodies as they were before the change, to compare against.

function old_tie(candidate: Stop, best: Stop) -> Bool
effects { pure }
{
    if candidate.window.value.end != best.window.value.end {
        return candidate.window.value.end < best.window.value.end
    }
    return candidate.parcel < best.parcel
}

function old_closing(stops: List<Stop>) -> List<Stop>
effects { pure }
{
    var sorted: List<Stop> = []
    for stop in stops {
        var placed: List<Stop> = []
        var inserted = false
        for other in sorted {
            if !inserted && stop.window.value.end < other.window.value.end {
                placed += [stop]
                inserted = true
            }
            placed += [other]
        }
        if !inserted {
            placed += [stop]
        }
        sorted = placed
    }
    return sorted
}

function old_nearest(depot: Point, stops: List<Stop>) -> List<Stop>
effects { pure }
{
    var left = stops
    var route: List<Stop> = []
    var here = depot
    while length(left) > 0 decreases { length(left) } {
        var best = 0
        for index in 1 .. length(left) {
            let candidate = left[index]
            let to_candidate = distance(here, candidate.place)
            let to_best = distance(here, left[best].place)
            if to_candidate < to_best || (to_candidate == to_best && old_tie(candidate, left[best])) {
                best = index
            }
        }
        route += [left[best]]
        here = left[best].place
        var rest: List<Stop> = []
        for index in 0 .. length(left) {
            if index != best {
                rest += [left[index]]
            }
        }
        left = rest
    }
    return route
}

function old_cheapest(depot: Point, stops: List<Stop>) -> List<Stop>
effects { pure }
{
    if length(stops) == 0 {
        return stops
    }
    var first = 0
    for index in 1 .. length(stops) {
        if distance(depot, stops[index].place) > distance(depot, stops[first].place) {
            first = index
        }
    }
    var route = [stops[first]]
    var left: List<Stop> = []
    for index in 0 .. length(stops) {
        if index != first {
            left += [stops[index]]
        }
    }
    while length(left) > 0 decreases { length(left) } {
        var chosen = 0
        var chosen_position = 0
        var chosen_cost = 0
        for index in 0 .. length(left) {
            let option = best_insertion(depot, route, left[index])
            if index == 0 || option.1 < chosen_cost {
                chosen = index
                chosen_position = option.0
                chosen_cost = option.1
            }
        }
        route = insert_at(route, left[chosen], chosen_position)
        var rest: List<Stop> = []
        for index in 0 .. length(left) {
            if index != chosen {
                rest += [left[index]]
            }
        }
        left = rest
    }
    return route
}

function next_seed(seed: Int64) -> Int64
effects { pure }
requires { seed >= 0 && seed < 1000003 }
ensures { result >= 0 && result < 1000003 }
{
    return (seed * 7919 + 13) % 1000003
}

// Stops on a small grid with few distinct window ends, so that distances
// and closing minutes tie often; ids repeat now and then.
function sample(seed: Int64, count: Int64) -> List<Stop>
effects { pure }
requires { seed >= 0 && seed < 1000003 && count >= 0 && count <= 20 }
{
    var stops: List<Stop> = []
    var state = seed
    let names = ["a", "b", "c", "d", "e", "f", "b"]
    for i in 0 .. count {
        state = next_seed(state)
        let x = 95 + state % 11
        state = next_seed(state)
        let y = 95 + state % 11
        state = next_seed(state)
        let end = 600 + (state % 3) * 60
        state = next_seed(state)
        let name = names[state % 7]
        stops += [Stop { parcel = name, place = point(x, y), window = window(480, end), service = Duration(2) }]
    }
    return stops
}

test "the three orders match the old ones on many small routes" {
    var same = true
    var seed = 1
    for round in 0 .. 60 {
        seed = next_seed(seed)
        let stops = sample(seed, round % 9)
        let depot = point(95 + round % 11, 100)
        same = same && nearest_neighbor(depot, stops) == old_nearest(depot, stops) && cheapest_insertion(depot, stops) == old_cheapest(depot, stops) && by_closing_window(stops) == old_closing(stops)
    }
    same
}

test "ties in nearest neighbor and closing window" {
    let s = Duration(2)
    let a = Stop { parcel = "a", place = point(110, 100), window = window(480, 700), service = s }
    let b = Stop { parcel = "b", place = point(100, 110), window = window(480, 600), service = s }
    let c = Stop { parcel = "c", place = point(90, 100), window = window(480, 600), service = s }
    let d = Stop { parcel = "a", place = point(100, 90), window = window(480, 700), service = s }
    route_ids(nearest_neighbor(point(100, 100), [a, b, c, d])) == route_ids(old_nearest(point(100, 100), [a, b, c, d])) && route_ids(by_closing_window([a, d, b, c])) == ["b", "c", "a", "a"] && by_closing_window([d, a]) == [d, a]
}
