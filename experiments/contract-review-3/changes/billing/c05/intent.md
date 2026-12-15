Lets the discount policy be set from the command language. Two new commands,
`tier MINIMUM RATE` and `cap RATE`, add (or replace) a volume tier and set the
cap on all discounts together; they go through three new functions in
`billing.pricing`: `tier_fits`, `with_tier` and `with_cap`. Tiers must still
rise in subtotal and in rate, and a tier that would break that is rejected
with a message. Lowering the cap below an existing tier must be possible, so
`DiscountPolicy` no longer requires every tier's rate to be within the cap,
and `volume_rate` now reports the reached tier's own rate, which may be above
the cap. `order_discount` applies the cap to the volume discount itself:
a volume discount above the cap is cut to the cap and marked capped,
promotions are still checked on what is left after that cut volume discount
and get nothing beyond the cap. For every policy that was valid before (each
tier within the cap) every discount, invoice and output is the same as
before, and the opening books are unchanged.
