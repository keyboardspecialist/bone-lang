An order could name the same promotion code twice (`with FIVE with FIVE`)
and, if the promotion was stackable, get it twice. This makes a repeated
code an error: a new `PricingError.promo_repeated(code)` is raised by a new
public `check_combination` in `billing.pricing`, which also takes over the
existing rule that a promotion that is not stackable may only be used alone.
A repeated code is reported before a promotion that cannot be combined, so
`with S with S` for a solo `S` is now `promo_repeated`. The failure is new in
the contracts of `check_combination` and `order_discount`; `build_invoice`
passes it on inside its existing `pricing` error, and the invoice command
refuses the invoice with "promotion CODE is given more than once" and changes
nothing. Orders whose codes are all different are discounted exactly as
before. The change also adds a `promos` command that lists the promotions,
one line each, through a new `statements::promo_line`.
