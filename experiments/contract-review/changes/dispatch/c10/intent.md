Tracking: add `last_event` and record events in one place.

Callers that print or check a parcel's latest event had to index the end of
its event list themselves; the new public `last_event` returns it, failing
with `unknown_parcel` for a parcel that is not tracked, like
`current_status`, which now uses it. `register` and `advance` both wrote the
history by copying the map, setting the parcel's list and rebuilding the
refined value; a private `with_event` now does that for both. `advance` reads
the latest event through `last_event` and checks the same refusals in the same
order. Its postcondition is restated as the parcel's exact new event list,
the old list followed by the new event, which says what the two clauses about
the list's length and its last event said and more. No behavior changes, and
callers keep every guarantee the contracts of `register`, `current_status`
and `advance` gave them.
