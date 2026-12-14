Customers who split a day's booking into several orders lose the volume
discount they would get for one order of the same parcels. This change adds
`customer_quotes`, which prices a day's orders together: each order is priced
exactly as `quote` prices it (its own parcel fees, fuel surcharge, rounding to
5 cents and the tariff minimum), except that the discount band is chosen by
the number of parcels its customer books across all the given orders, which
`customer_parcels` counts. A customer with a single order gets the same quote
as before. It fails with `empty_order` on the first order without parcels.
The pricing steps of `quote` move into a private helper that takes the parcel
count for the discount band as an argument; `quote` passes its own number of
parcels, so its contract and every quote it returns are unchanged.
