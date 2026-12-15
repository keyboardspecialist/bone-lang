Fleet: vehicles that are loaded by weight alone.

Two of our vehicles, the flatbed truck and the cargo bike with a trailer, are
never measured for volume, and dispatchers have been typing a made-up liters
figure for them, which then refuses parcels that would fit. A vehicle may now
be described with 0 liters, or with the word `any` in place of LITERS on the
command line, meaning that it is loaded by weight alone. The `Vehicle`
invariant admits a `max_liters` of 0 for this; every other bound on a vehicle
stays as it was. The new `volume_limit` gives the liters a vehicle may hold:
its own limit, or for a vehicle loaded by weight alone the 20000 liters that
are the most any vehicle may hold, so volume never refuses it a parcel.
Wherever a vehicle's volume is measured (what it may carry, what is left on
it, whether a load is within capacity, the order in which vehicles are filled,
how full it is), such a vehicle counts as holding 20000 liters. The driver's
manifest heading says `, by weight` for such a vehicle. Vehicles with a volume
limit are loaded, ordered, planned and reported exactly as before, and no
other result changes.
