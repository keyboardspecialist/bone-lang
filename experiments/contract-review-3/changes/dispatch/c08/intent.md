Routing, loading and schedule: pull repeated code into helpers.

Three pieces of code were written out twice. In routing, `nearest_neighbor`
and `cheapest_insertion` each rebuilt the list of stops left without the one
just placed, and `nearest_neighbor` chose the next stop inline; they now use
`without` and `nearest_index`, which keeps the same tie-breaks (earlier
closing window, then the smaller id, then the earlier position). In loading,
`add_parcel` and `first_fit_decreasing` each built the grown `Load` by hand;
both now call `with_parcel`. In schedule, `fits_shift` and `check_route`
each worked out whether the driver's break was missed and how much break is
still owed after the return; `break_standing` now does it once, and
`check_route` reports the same errors in the same order (a missed window, then
a missed break, then an overrun shift) with the same numbers. This is a
refactoring only: every route, load, timeline, error and report is the same
as before, and no public contract changes.
