module dispatch.change_tests

use dispatch.time.Minute
use dispatch.tracking.Event
use dispatch.tracking.History
use dispatch.tracking.Status
use dispatch.tracking.TrackingError
use dispatch.tracking.advance
use dispatch.tracking.current_status
use dispatch.tracking.empty_history
use dispatch.tracking.last_event
use dispatch.tracking.register

function two() -> History
effects { fails<TrackingError> }
{
    var history = empty_history()
    try register(history, "a", Minute(420))
    try register(history, "b", Minute(430))
    try advance(history, "a", Status.loaded, Minute(470), "v1")
    return history
}

test "the last event of a parcel, and of one that is not tracked" {
    let history = try two()
    let a = try last_event(history, "a")
    let b = try last_event(history, "b")
    let missing = try last_event(history, "zz") recover {
        e: Event => false
        unknown_parcel(id) => id == "zz"
        TrackingError => false
    }
    a == Event { status = Status.loaded, at = Minute(470), note = "v1" } && b == Event { status = Status.created, at = Minute(430), note = "" } && missing
}

test "advance appends one event and leaves the other parcels alone" {
    var history = try two()
    let before = history
    try advance(history, "a", Status.out_for_delivery, Minute(480), "")
    let status = try current_status(history, "a")
    length(history.value) == 2 && history.value["b"] == before.value["b"] && length(history.value["a"]) == 3 && status == Status.out_for_delivery && keys(history.value) == ["a", "b"]
}

test "a refused change leaves the history as it was" {
    var history = try two()
    let before = history
    let refused = try advance(history, "b", Status.delivered, Minute(500), "") recover {
        () => false
        illegal_transition(id, from, to) => id == "b" && from == Status.created && to == Status.delivered
        TrackingError => false
    }
    refused && history == before
}
