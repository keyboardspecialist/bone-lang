Fleet: keep the rules of each vehicle kind in one place.

`can_carry` mixed the capacity check with a hard-coded bike branch, and
`kind_named` repeated every kind name that `kind_name` already spells out.
This adds `all_kinds`, `takes_fragile` (only a bike refuses fragile parcels)
and a private `parcel_limit` (a bike's limit is `bike_parcel_limit`, 5 kg by
chargeable weight; vans and trucks have none), and rewrites `can_carry` to
apply the capacity check first and then the rules of the vehicle's kind.
`kind_named` now looks the name up through `kind_name` over `all_kinds`, so a
new kind needs its name written once. No result changes: a parcel must still
fit the empty vehicle, a bike still takes no fragile parcel and none whose
chargeable weight is above 5 kg, and vans and trucks are limited only by
their capacity. The contracts of the existing functions are unchanged.
