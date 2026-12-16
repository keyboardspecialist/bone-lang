Pricing: no same-day delivery to the remote zone.

Drivers cannot reach the remote zone (beyond 20 km of the depot) and be back
in time for the rest of a same-day run, so we stop selling same-day there.
`same_day_served` says which zones have same-day service (all but remote), and
the new `check_service` refuses a same-day parcel to the remote zone with the
new error `PricingError.same_day_out_of_area(order, parcel, zone)`. `quote`
checks every parcel this way, in order, and fails with that error for the
first same-day parcel to the remote zone; an empty order still fails with
`empty_order` first. The new `quote_all` prices a list of orders in turn and
fails with the first order's failure; the command line now prices through it,
and `explain_pricing` gives the message, so a request with such a parcel
prints `error: parcel P of order O cannot go same-day to the remote zone` and
exits with 2. Every other order, including express and standard parcels to
the remote zone, is priced exactly as before, and every other message and exit
status of the command line is unchanged.
