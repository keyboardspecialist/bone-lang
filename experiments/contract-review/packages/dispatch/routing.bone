module dispatch.routing

use dispatch.geo.Point
use dispatch.geo.distance
use dispatch.parcels.Parcel
use dispatch.parcels.handling_minutes
use dispatch.time.Duration
use dispatch.time.Window

/// A place a vehicle stops at to deliver one parcel.
public record Stop {
    parcel: Text,
    place: Point,
    window: Window,
    service: Duration,
}

/// The stop that delivers parcel.
public function stop_for(parcel: Parcel) -> Stop
effects { pure }
ensures {
    result.parcel == parcel.id
    result.place == parcel.destination
    result.window == parcel.window
    result.service.value == handling_minutes(parcel)
}
{
    return Stop { parcel = parcel.id, place = parcel.destination, window = parcel.window, service = Duration(handling_minutes(parcel)) }
}

/// The stops that deliver parcels, in the same order.
public function stops_for(parcels: List<Parcel>) -> List<Stop>
effects { pure }
ensures {
    length(result) == length(parcels)
    all i in 0 .. length(result) { result[i].parcel == parcels[i].id }
}
{
    var stops: List<Stop> = []
    for parcel in parcels {
        stops += [stop_for(parcel)]
    }
    return stops
}

/// Whether two lists hold the same stops, each as often, in any order.
public function same_stops(first: List<Stop>, second: List<Stop>) -> Bool
effects { pure }
{
    if length(first) != length(second) {
        return false
    }
    return all s in first { (count t in first { t == s }) == (count t in second { t == s }) }
}

/// The parcel ids of route, in order.
public function route_ids(route: List<Stop>) -> List<Text>
effects { pure }
ensures { length(result) == length(route) }
{
    var ids: List<Text> = []
    for stop in route {
        ids += [stop.parcel]
    }
    return ids
}

/// The length in blocks of each leg of route: depot to the first stop,
/// stop to stop, and the last stop back to the depot. An empty route has
/// no legs.
public function leg_blocks(depot: Point, route: List<Stop>) -> List<Int64>
effects { pure }
ensures {
    length(route) == 0 || length(result) == length(route) + 1
    all b in result { b >= 0 }
}
{
    var legs: List<Int64> = []
    if length(route) == 0 {
        return legs
    }
    var here = depot
    for stop in route {
        legs += [distance(here, stop.place)]
        here = stop.place
    }
    legs += [distance(here, depot)]
    return legs
}

/// The length in blocks of a tour from depot through route and back.
public function tour_blocks(depot: Point, route: List<Stop>) -> Int64
effects { pure }
ensures { result == sum b in leg_blocks(depot, route) { b } }
{
    var total = 0
    for leg in leg_blocks(depot, route) {
        total += leg
    }
    return total
}

/// Whether candidate should be visited before best when both are equally
/// near: the window that closes earlier first, then the smaller parcel id.
function earlier_tie(candidate: Stop, best: Stop) -> Bool
effects { pure }
{
    if candidate.window.value.end != best.window.value.end {
        return candidate.window.value.end < best.window.value.end
    }
    return candidate.parcel < best.parcel
}

/// stops ordered by the minute their window closes, earliest first; stops
/// that close together keep their order.
public function by_closing_window(stops: List<Stop>) -> List<Stop>
effects { pure }
ensures {
    same_stops(result, stops)
    all i in 1 .. length(result) { result[i - 1].window.value.end <= result[i].window.value.end }
}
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

/// A route through stops built by always driving to the nearest stop not
/// yet visited, starting from depot. Of stops at the same distance, the
/// one whose window closes first is visited first, then the smaller id.
public function nearest_neighbor(depot: Point, stops: List<Stop>) -> List<Stop>
effects { pure }
ensures { same_stops(result, stops) }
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
            if to_candidate < to_best || (to_candidate == to_best && earlier_tie(candidate, left[best])) {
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

/// The extra blocks of putting stop into route before position: a position
/// of length(route) puts it last.
public function insertion_cost(depot: Point, route: List<Stop>, stop: Stop, position: Int64) -> Int64
effects { pure }
requires { position >= 0 && position <= length(route) }
{
    let before = if position == 0 { depot } else { route[position - 1].place }
    let after = if position == length(route) { depot } else { route[position].place }
    return distance(before, stop.place) + distance(stop.place, after) - distance(before, after)
}

/// The cheapest position to put stop into route and what it costs. Of
/// equally cheap positions the earliest wins.
public function best_insertion(depot: Point, route: List<Stop>, stop: Stop) -> (Int64, Int64)
effects { pure }
ensures {
    result.0 >= 0 && result.0 <= length(route)
    result.1 == insertion_cost(depot, route, stop, result.0)
    all p in 0 .. length(route) + 1 { result.1 <= insertion_cost(depot, route, stop, p) }
}
{
    var best_position = 0
    var best_cost = insertion_cost(depot, route, stop, 0)
    for position in 1 .. length(route) + 1 {
        let cost = insertion_cost(depot, route, stop, position)
        if cost < best_cost {
            best_position = position
            best_cost = cost
        }
    }
    return (best_position, best_cost)
}

/// route with stop put in before position.
public function insert_at(route: List<Stop>, stop: Stop, position: Int64) -> List<Stop>
effects { pure }
requires { position >= 0 && position <= length(route) }
ensures {
    length(result) == length(route) + 1
    result[position] == stop
}
{
    var placed: List<Stop> = []
    for index in 0 .. length(route) {
        if index == position {
            placed += [stop]
        }
        placed += [route[index]]
    }
    if position == length(route) {
        placed += [stop]
    }
    return placed
}

/// A route through stops built by cheapest insertion: it starts with the
/// stop farthest from depot, then repeatedly puts in, at its cheapest
/// position, the stop that adds the fewest blocks. Ties go to the stop
/// that comes first in stops.
public function cheapest_insertion(depot: Point, stops: List<Stop>) -> List<Stop>
effects { pure }
ensures { same_stops(result, stops) }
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

/// route with the stops at first and second exchanged.
public function swap_stops(route: List<Stop>, first: Int64, second: Int64) -> List<Stop>
effects { pure }
requires { first >= 0 && first < length(route) && second >= 0 && second < length(route) }
ensures {
    length(result) == length(route)
    result[first] == route[second] && result[second] == route[first]
}
{
    var swapped = route
    swapped[first] = route[second]
    swapped[second] = route[first]
    return swapped
}

/// Improves route by exchanging pairs of stops: each pass applies the one
/// exchange that shortens the tour most, the first such pair on a tie,
/// and passes repeat until no exchange helps or there have been as many
/// passes as stops.
public function improve_by_swaps(depot: Point, route: List<Stop>) -> List<Stop>
effects { pure }
ensures {
    same_stops(result, route)
    tour_blocks(depot, result) <= tour_blocks(depot, route)
}
{
    var best = route
    var best_blocks = tour_blocks(depot, route)
    var passes = 0
    var improved = true
    while improved && passes < length(route) decreases { length(route) - passes } {
        improved = false
        passes += 1
        var pass_best = best
        var pass_blocks = best_blocks
        for i in 0 .. length(best) {
            for j in i + 1 .. length(best) {
                let candidate = swap_stops(best, i, j)
                let blocks = tour_blocks(depot, candidate)
                if blocks < pass_blocks {
                    pass_best = candidate
                    pass_blocks = blocks
                }
            }
        }
        if pass_blocks < best_blocks {
            best = pass_best
            best_blocks = pass_blocks
            improved = true
        }
    }
    return best
}
