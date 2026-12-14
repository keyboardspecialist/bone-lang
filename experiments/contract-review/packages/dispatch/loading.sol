module dispatch.loading

use dispatch.fleet.Vehicle
use dispatch.fleet.can_carry
use dispatch.fleet.largest_first
use dispatch.parcels.Parcel
use dispatch.parcels.chargeable_grams
use dispatch.time.larger
use dispatch.time.round_div

/// What one vehicle carries, before its totals are checked.
public record RawLoad {
    vehicle: Text,
    parcels: List<Parcel>,
    grams: Int64,
    liters: Int64,
}

/// What one vehicle carries, with its total weight and volume kept equal
/// to those of its parcels.
public type Load = refined RawLoad where self.grams == (sum p in self.parcels { p.weight.value }) && self.liters == (sum p in self.parcels { p.volume.value })

/// The loads of the fleet, one per vehicle in the order they were filled,
/// and the parcels no vehicle could take.
public record Assignment {
    loads: List<Load>,
    unassigned: List<Parcel>,
}

/// Why a parcel cannot be loaded or unloaded.
public enum LoadError {
    over_weight(vehicle: Text, excess: Int64),
    over_volume(vehicle: Text, excess: Int64),
    not_carriable(vehicle: Text, parcel: Text),
    already_loaded(parcel: Text),
    not_loaded(parcel: Text),
    wrong_vehicle(vehicle: Text),
    unknown_vehicle(vehicle: Text),
}

/// A load for vehicle that holds nothing.
public function empty_load(vehicle: Vehicle) -> Load
effects { pure }
ensures {
    result.value.vehicle == vehicle.value.id
    length(result.value.parcels) == 0
}
{
    return Load(RawLoad { vehicle = vehicle.value.id, parcels = [], grams = 0, liters = 0 })
}

/// The grams vehicle can still take on top of load.
public function remaining_grams(load: Load, vehicle: Vehicle) -> Int64
effects { pure }
requires { load.value.vehicle == vehicle.value.id }
ensures { result == vehicle.value.max_grams - load.value.grams }
{
    return vehicle.value.max_grams - load.value.grams
}

/// The liters vehicle can still take on top of load.
public function remaining_liters(load: Load, vehicle: Vehicle) -> Int64
effects { pure }
requires { load.value.vehicle == vehicle.value.id }
ensures { result == vehicle.value.max_liters - load.value.liters }
{
    return vehicle.value.max_liters - load.value.liters
}

/// Whether parcel can go into load on vehicle: the vehicle may carry it,
/// and its weight and volume fit in what is left.
public function fits(load: Load, vehicle: Vehicle, parcel: Parcel) -> Bool
effects { pure }
requires { load.value.vehicle == vehicle.value.id }
ensures { !result || (parcel.weight.value <= remaining_grams(load, vehicle) && parcel.volume.value <= remaining_liters(load, vehicle)) }
{
    return can_carry(vehicle, parcel) && parcel.weight.value <= remaining_grams(load, vehicle) && parcel.volume.value <= remaining_liters(load, vehicle)
}

/// Puts parcel into load on vehicle.
public function add_parcel(load: inout Load, vehicle: Vehicle, parcel: Parcel) -> ()
effects { fails<LoadError> }
ensures {
    load.value.parcels == old(load).value.parcels + [parcel]
    load.value.vehicle == old(load).value.vehicle
}
fails {
    LoadError.wrong_vehicle(vehicle.value.id) when load.value.vehicle != vehicle.value.id
    LoadError.already_loaded(parcel.id) when any p in load.value.parcels { p.id == parcel.id }
    LoadError.not_carriable(vehicle.value.id, parcel.id) when !can_carry(vehicle, parcel)
    LoadError.over_weight(vehicle.value.id, parcel.weight.value - remaining_grams(load, vehicle)) when parcel.weight.value > remaining_grams(load, vehicle)
    LoadError.over_volume(vehicle.value.id, parcel.volume.value - remaining_liters(load, vehicle)) when parcel.volume.value > remaining_liters(load, vehicle)
}
{
    let raw = load.value
    load = Load(RawLoad { vehicle = raw.vehicle, parcels = raw.parcels + [parcel], grams = raw.grams + parcel.weight.value, liters = raw.liters + parcel.volume.value })
}

/// Takes the parcel with id out of load and returns it.
public function remove_parcel(load: inout Load, id: Text) -> Parcel
effects { fails<LoadError> }
ensures {
    result.id == id
    length(load.value.parcels) == length(old(load).value.parcels) - 1
    all p in load.value.parcels { p.id != id }
}
fails { LoadError.not_loaded(id) when all p in load.value.parcels { p.id != id } }
{
    let raw = load.value
    var kept: List<Parcel> = []
    var removed = raw.parcels[0]
    for parcel in raw.parcels {
        if parcel.id == id {
            removed = parcel
        } else {
            kept += [parcel]
        }
    }
    load = Load(RawLoad { vehicle = raw.vehicle, parcels = kept, grams = raw.grams - removed.weight.value, liters = raw.liters - removed.volume.value })
    return removed
}

/// Whether first should be placed before second: heavier by chargeable
/// weight first, then the smaller id.
function place_before(first: Parcel, second: Parcel) -> Bool
effects { pure }
{
    let a = chargeable_grams(first)
    let b = chargeable_grams(second)
    if a != b {
        return a > b
    }
    return first.id < second.id
}

/// parcels, heaviest by chargeable weight first.
public function heaviest_first(parcels: List<Parcel>) -> List<Parcel>
effects { pure }
ensures {
    length(result) == length(parcels)
    all i in 1 .. length(result) { chargeable_grams(result[i - 1]) >= chargeable_grams(result[i]) }
}
{
    var sorted: List<Parcel> = []
    for parcel in parcels {
        var placed: List<Parcel> = []
        var inserted = false
        for other in sorted {
            if !inserted && place_before(parcel, other) {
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

/// Whether load stays within vehicle's capacity.
public function within_capacity(load: Load, vehicle: Vehicle) -> Bool
effects { pure }
{
    return load.value.grams <= vehicle.value.max_grams && load.value.liters <= vehicle.value.max_liters
}

/// Assigns parcels to the fleet by first-fit decreasing: the parcels,
/// heaviest by chargeable weight first, each go to the first vehicle, in
/// the order largest_first fills them, that can still take it. A parcel no
/// vehicle can take is left unassigned. There is one load per vehicle,
/// empty ones included.
public function first_fit_decreasing(parcels: List<Parcel>, fleet: List<Vehicle>) -> Assignment
effects { pure }
ensures {
    length(result.loads) == length(fleet)
    length(result.unassigned) + sum l in result.loads { length(l.value.parcels) } == length(parcels)
}
{
    let vehicles = largest_first(fleet)
    var loads: List<Load> = []
    for vehicle in vehicles {
        loads += [empty_load(vehicle)]
    }
    var unassigned: List<Parcel> = []
    for parcel in heaviest_first(parcels) {
        var placed = false
        for index in 0 .. length(vehicles) {
            if !placed && fits(loads[index], vehicles[index], parcel) {
                let raw = loads[index].value
                loads[index] = Load(RawLoad { vehicle = raw.vehicle, parcels = raw.parcels + [parcel], grams = raw.grams + parcel.weight.value, liters = raw.liters + parcel.volume.value })
                placed = true
            }
        }
        if !placed {
            unassigned += [parcel]
        }
    }
    return Assignment { loads = loads, unassigned = unassigned }
}

/// The load of the vehicle with id, or none when the assignment has none.
public function load_of(assignment: Assignment, id: Text) -> Option<Load>
effects { pure }
ensures {
    match result {
        some(load) => load.value.vehicle == id
        none => all l in assignment.loads { l.value.vehicle != id }
    }
}
{
    for load in assignment.loads {
        if load.value.vehicle == id {
            return Option.some(load)
        }
    }
    return Option.none
}

/// Moves the parcel with id from whichever load holds it to the load of
/// vehicle.
public function move_parcel(assignment: inout Assignment, id: Text, vehicle: Vehicle) -> ()
effects { fails<LoadError> }
ensures {
    length(assignment.loads) == length(old(assignment).loads)
}
fails {
    LoadError.unknown_vehicle(vehicle.value.id) when all l in assignment.loads { l.value.vehicle != vehicle.value.id }
    not_loaded(_)
    not_carriable(_, _)
    over_weight(_, _)
    over_volume(_, _)
}
{
    var source = -1
    var target = -1
    for index in 0 .. length(assignment.loads) {
        let load = assignment.loads[index]
        if any p in load.value.parcels { p.id == id } {
            source = index
        }
        if load.value.vehicle == vehicle.value.id {
            target = index
        }
    }
    if source < 0 {
        fail LoadError.not_loaded(id)
    }
    if source == target {
        return ()
    }
    var from = assignment.loads[source]
    var to = assignment.loads[target]
    let parcel = try remove_parcel(from, id) recover {
        found: Parcel => found
        other: LoadError => {
            fail other
        }
    }
    try add_parcel(to, vehicle, parcel) recover {
        () => {}
        wrong_vehicle(_) => {
            fail LoadError.unknown_vehicle(vehicle.value.id)
        }
        already_loaded(_) => {
            fail LoadError.not_loaded(id)
        }
        other: LoadError => {
            fail other
        }
    }
    assignment.loads[source] = from
    assignment.loads[target] = to
}

/// The order to put parcels into a vehicle so that each comes to hand when
/// it is delivered: the reverse of the delivery order.
public function load_order(delivery: List<Parcel>) -> List<Parcel>
effects { pure }
ensures {
    length(result) == length(delivery)
    all i in 0 .. length(result) { result[i] == delivery[length(delivery) - 1 - i] }
}
{
    var order: List<Parcel> = []
    var index = length(delivery) - 1
    while index >= 0 decreases { index + 1 } {
        order += [delivery[index]]
        index -= 1
    }
    return order
}

/// How full load leaves vehicle, as a whole percentage of whichever of
/// weight and volume is fuller, rounded to the nearest percent.
public function fill_percent(load: Load, vehicle: Vehicle) -> Int64
effects { pure }
requires { load.value.vehicle == vehicle.value.id && within_capacity(load, vehicle) }
ensures { result >= 0 && result <= 100 }
{
    let by_weight = round_div(load.value.grams * 100, vehicle.value.max_grams)
    let by_volume = round_div(load.value.liters * 100, vehicle.value.max_liters)
    return larger(by_weight, by_volume)
}

/// The number of parcels assigned to a vehicle.
public function assigned_count(assignment: Assignment) -> Int64
effects { pure }
ensures { result >= 0 }
{
    return sum l in assignment.loads { length(l.value.parcels) }
}
