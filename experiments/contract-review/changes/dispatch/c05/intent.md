Several contracts in `parcels` and `geo` promise less than callers rely on.
This change states what the functions already do, without changing any body.
`by_urgency` now promises that its result holds exactly the given parcels
(through a new public predicate `same_parcels`, the parcel counterpart of
`routing::same_stops`) and that no parcel is more urgent than the one before
it, so the closing-window and id tie-breaks are part of the contract and not
only the priority rank. `more_urgent` states its three-level order.
`travel_minutes` and `billable_kilometers` state that they round up to the
whole minute and kilometer, and `zone_limit` states its four limits. No
result changes and no precondition is added; callers only gain guarantees.
