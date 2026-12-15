module dispatch.geo

use dispatch.time.ceil_div

/// The coordinates of a place before they are checked, in blocks of 100
/// meters east and north of the south-west corner of the service area.
public record RawPoint {
    x: Int64,
    y: Int64,
}

/// A place in the service area, a square of 50 by 50 kilometers.
public type Point = refined RawPoint where self.x >= 0 && self.x <= 500 && self.y >= 0 && self.y <= 500

/// A vehicle's average speed in kilometers per hour.
public type Speed = refined Int64 where self >= 5 && self <= 120

/// Delivery zones by road distance from the depot, nearest first.
public enum Zone {
    central,
    inner,
    outer,
    remote,
}

/// The place at x, y.
public function point(x: Int64, y: Int64) -> Point
effects { pure }
requires { x >= 0 && x <= 500 && y >= 0 && y <= 500 }
ensures { result.value.x == x && result.value.y == y }
{
    return Point(RawPoint { x = x, y = y })
}

/// The absolute value of n.
function magnitude(n: Int64) -> Int64
effects { pure }
{
    return if n < 0 { -n } else { n }
}

/// The road distance between two places in blocks: the grid is driven
/// along its streets, so this is the Manhattan distance.
public function distance(from: Point, to: Point) -> Int64
effects { pure }
ensures {
    result == magnitude(from.value.x - to.value.x) + magnitude(from.value.y - to.value.y)
    result >= 0 && result <= 1000
}
{
    return magnitude(from.value.x - to.value.x) + magnitude(from.value.y - to.value.y)
}

/// The upper bound in blocks of each zone but the last.
public function zone_limit(zone: Zone) -> Int64
effects { pure }
{
    return match zone {
        central => 30
        inner => 80
        outer => 200
        remote => 1000
    }
}

/// The zone of place, by its distance from the depot. A place exactly on a
/// limit belongs to the nearer zone.
public function zone_of(depot: Point, place: Point) -> Zone
effects { pure }
ensures { distance(depot, place) <= zone_limit(result) }
{
    let blocks = distance(depot, place)
    if blocks <= zone_limit(Zone.central) {
        return Zone.central
    }
    if blocks <= zone_limit(Zone.inner) {
        return Zone.inner
    }
    if blocks <= zone_limit(Zone.outer) {
        return Zone.outer
    }
    return Zone.remote
}

/// The name of zone as it is printed.
public function zone_name(zone: Zone) -> Text
effects { pure }
{
    return match zone {
        central => "central"
        inner => "inner"
        outer => "outer"
        remote => "remote"
    }
}

/// The minutes needed to drive blocks at speed, rounded up to a whole
/// minute. A block is a tenth of a kilometer, so it takes 6 / speed
/// minutes.
public function travel_minutes(blocks: Int64, speed: Speed) -> Int64
effects { pure }
requires { blocks >= 0 && blocks <= 1000000 }
ensures { result >= 0 }
{
    return ceil_div(blocks * 6, speed.value)
}

/// The minutes to drive from one place to another at speed.
public function drive_minutes(from: Point, to: Point, speed: Speed) -> Int64
effects { pure }
ensures { result == travel_minutes(distance(from, to), speed) }
{
    return travel_minutes(distance(from, to), speed)
}

/// The position in candidates of the place nearest to origin, or none for
/// no candidates. Of places at the same distance the first wins.
public function nearest(origin: Point, candidates: List<Point>) -> Option<Int64>
effects { pure }
ensures {
    (result == Option.none) == (length(candidates) == 0)
    match result {
        some(index) => all p in candidates { distance(origin, candidates[index]) <= distance(origin, p) }
        none => true
    }
}
{
    var best = -1
    var best_blocks = 0
    for index in 0 .. length(candidates) {
        let blocks = distance(origin, candidates[index])
        if best < 0 || blocks < best_blocks {
            best = index
            best_blocks = blocks
        }
    }
    if best < 0 {
        return Option.none
    }
    return Option.some(best)
}

/// blocks as kilometers with one decimal, `12.3 km`.
public function format_blocks(blocks: Int64) -> Text
effects { pure }
requires { blocks >= 0 && blocks <= 1000000 }
{
    return to_text(blocks / 10) + "." + to_text(blocks % 10) + " km"
}

/// blocks as whole kilometers for billing: part of a kilometer counts as a
/// whole one, but a trip of no distance is free.
public function billable_kilometers(blocks: Int64) -> Int64
effects { pure }
requires { blocks >= 0 && blocks <= 1000000 }
ensures { result >= 0 }
{
    return ceil_div(blocks, 10)
}
