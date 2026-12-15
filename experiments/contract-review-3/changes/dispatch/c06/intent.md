Parcels: accept heavy and bulky parcels, up to 70 kg and 500 liters.

We have been turning away furniture and appliance parcels because a parcel
could weigh at most 40 kg and hold at most 300 liters. The `Grams` invariant
now admits up to 70000 grams and `Liters` up to 500, and the command line reads
parcels within the new bounds. A parcel above 40 kg is heavy (`is_heavy`,
`heavy_limit`): it is carried to the door by two people, so it takes five more
minutes of handling at the stop and a handling charge of 6.00 on top of the
fragile and signature charges. Driver manifests mark a heavy parcel with
`heavy`, and the day summary lists the heavy parcels on the routes on a line
of their own after the unassigned parcels, only when there are any. The
weight tiers are unchanged and simply run on past 40 kg; bikes still take no
parcel above their 5 kg limit. A parcel of 40 kg or less, and every order made
only of such parcels, is planned, priced and reported exactly as before.
