Tracking: one place that appends events, exact lookups, numbered delivery runs.

`register` and `advance` each copied the history map, wrote the parcel's
event list and rebuilt the refined `History`; a private `append_event` now
does that for both, and keeps a parcel's events in time order. The checks of
`advance` share small helpers (`last_of`, `check_order`, `attempts_in`) and
run in the same order as before: an illegal transition, then an event earlier
than the last, then a parcel out of attempts. `register` and `advance` refuse
exactly what they refused before, for the same reasons, and their `fails`
contracts are unchanged. The lookups get the postconditions they were
missing: `current_status` returns the status of the last event, `attempts`
the number of delivery runs, and `with_status` exactly the parcels whose
latest status is the one asked for. Timelines now number the delivery runs,
`10:15 out-for-delivery 2`; every other timeline line, and every other result,
is as before.
