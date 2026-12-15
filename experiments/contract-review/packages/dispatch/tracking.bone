module dispatch.tracking

use dispatch.time.Minute
use dispatch.time.format_clock

/// Where a parcel is in its life.
public enum Status {
    created,
    loaded,
    out_for_delivery,
    delivered,
    failed,
    returned,
}

/// One change of a parcel's status.
public record Event {
    status: Status,
    at: Minute,
    note: Text,
}

/// The events of every parcel being tracked, by parcel id, oldest event
/// first. Every parcel has at least its `created` event.
public type History = refined Map<Text, List<Event>> where all (_, events) in self { length(events) > 0 }

/// Why a status change is refused.
public enum TrackingError {
    already_registered(id: Text),
    unknown_parcel(id: Text),
    illegal_transition(id: Text, from: Status, to: Status),
    out_of_order(id: Text, at: Int64),
    too_many_attempts(id: Text),
}

/// The most delivery attempts a parcel gets before it must go back.
public function max_attempts() -> Int64
effects { pure }
ensures { result > 0 }
{
    return 3
}

/// A history that tracks no parcel.
public function empty_history() -> History
effects { pure }
ensures { length(result.value) == 0 }
{
    let events: Map<Text, List<Event>> = [:]
    return History(events)
}

/// The name of a status as it is printed.
public function status_name(status: Status) -> Text
effects { pure }
{
    return match status {
        created => "created"
        loaded => "loaded"
        out_for_delivery => "out-for-delivery"
        delivered => "delivered"
        failed => "failed"
        returned => "returned"
    }
}

/// Whether a parcel in status can change no further.
public function is_terminal(status: Status) -> Bool
effects { pure }
ensures { result == (status == Status.delivered || status == Status.returned) }
{
    return status == Status.delivered || status == Status.returned
}

/// Whether a parcel may go from one status to another. A loaded parcel may
/// be unloaded again; a failed delivery is tried again or sent back.
public function allowed(from: Status, to: Status) -> Bool
effects { pure }
ensures { !(is_terminal(from) && result) }
{
    return match from {
        created => to == Status.loaded
        loaded => to == Status.out_for_delivery || to == Status.created
        out_for_delivery => to == Status.delivered || to == Status.failed
        failed => to == Status.out_for_delivery || to == Status.returned
        delivered => false
        returned => false
    }
}

/// Starts tracking parcel id with a `created` event at minute at.
public function register(history: inout History, id: Text, at: Minute) -> ()
effects { fails<TrackingError> }
ensures {
    length(history.value) == length(old(history).value) + 1
    history.value[id] == [Event { status = Status.created, at = at, note = "" }]
}
fails { TrackingError.already_registered(id) when get(history.value, id) != Option.none }
{
    var events = history.value
    events[id] = [Event { status = Status.created, at = at, note = "" }]
    history = History(events)
}

/// The latest status of parcel id.
public function current_status(history: History, id: Text) -> Status
effects { fails<TrackingError> }
fails { TrackingError.unknown_parcel(id) when get(history.value, id) == Option.none }
{
    let events = history.value[id]
    return events[length(events) - 1].status
}

/// How many times parcel id has gone out for delivery.
public function attempts(history: History, id: Text) -> Int64
effects { fails<TrackingError> }
ensures { result >= 0 }
fails { TrackingError.unknown_parcel(id) when get(history.value, id) == Option.none }
{
    return count e in history.value[id] { e.status == Status.out_for_delivery }
}

/// Moves parcel id to status to at minute at, with a note. A change must
/// be allowed from the current status, must not be earlier than the last
/// event, and a parcel that has used up its attempts cannot go out again.
public function advance(history: inout History, id: Text, to: Status, at: Minute, note: Text) -> ()
effects { fails<TrackingError> }
ensures {
    length(history.value) == length(old(history).value)
    length(history.value[id]) == length(old(history).value[id]) + 1
    history.value[id][length(history.value[id]) - 1] == Event { status = to, at = at, note = note }
}
fails {
    TrackingError.unknown_parcel(id) when get(history.value, id) == Option.none
    illegal_transition(_, _, _)
    out_of_order(_, _)
    too_many_attempts(_)
}
{
    var events = history.value
    let past = events[id]
    let last = past[length(past) - 1]
    if !allowed(last.status, to) {
        fail TrackingError.illegal_transition(id, last.status, to)
    }
    if at.value < last.at.value {
        fail TrackingError.out_of_order(id, at.value)
    }
    if to == Status.out_for_delivery {
        let tried = count e in past { e.status == Status.out_for_delivery }
        if tried >= max_attempts() {
            fail TrackingError.too_many_attempts(id)
        }
    }
    events[id] = past + [Event { status = to, at = at, note = note }]
    history = History(events)
}

/// Moves every parcel in ids to status to at minute at, or none of them
/// when one of the changes is refused.
public function advance_all(history: inout History, ids: List<Text>, to: Status, at: Minute) -> ()
effects { fails<TrackingError> }
ensures { length(history.value) == length(old(history).value) }
{
    for id in ids {
        try advance(history, id, to, at, "")
    }
}

/// The ids of the parcels whose latest status is status, in the order they
/// were registered.
public function with_status(history: History, status: Status) -> List<Text>
effects { pure }
ensures { length(result) <= length(history.value) }
{
    var ids: List<Text> = []
    for (id, events) in history.value {
        if events[length(events) - 1].status == status {
            ids += [id]
        }
    }
    return ids
}

/// How many parcels are in each status, by status name, for the statuses
/// at least one parcel is in, in the order the statuses are declared.
public function status_counts(history: History) -> Map<Text, Int64>
effects { pure }
ensures { (sum (_, n) in result { n }) == length(history.value) }
{
    let order = [Status.created, Status.loaded, Status.out_for_delivery, Status.delivered, Status.failed, Status.returned]
    var counts: Map<Text, Int64> = [:]
    for status in order {
        let n = count (_, events) in history.value { events[length(events) - 1].status == status }
        if n > 0 {
            counts[status_name(status)] = n
        }
    }
    return counts
}

/// The events of parcel id as lines, `09:05 loaded`, with the note after
/// a dash when there is one.
public function history_lines(history: History, id: Text) -> List<Text>
effects { fails<TrackingError> }
ensures { length(result) == length(history.value[id]) }
fails { TrackingError.unknown_parcel(id) when get(history.value, id) == Option.none }
{
    var lines: List<Text> = []
    for event in history.value[id] {
        var line = format_clock(event.at.value) + " " + status_name(event.status)
        if event.note != "" {
            line += " - " + event.note
        }
        lines += [line]
    }
    return lines
}
