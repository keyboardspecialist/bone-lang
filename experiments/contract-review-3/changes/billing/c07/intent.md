When an order's promotion codes break more than one rule, the clerk is told
about the wrong one: a solo code in a stack is reported as "cannot be
combined" even when another code on the order has expired, and removing the
solo code then only leads to a second refusal. The codes of an order are now
checked one rule at a time, in the order they should be fixed, by a new
`pricing::check_promos`: first every code must be valid on the day, then no
code may be given twice, then a code that is not stackable must be alone;
only after these does `order_discount` take the discounts and check each
code's minimum on what is left, as before. Within a rule the first code in
the list that breaks it is reported. A code given twice used to be applied
twice and is now refused with the new `promo_repeated`. So an expired code
now wins over a stacking conflict and over a missed minimum, and a stacking
conflict still wins over a missed minimum. Orders whose codes break no rule
get exactly the discount they got before. A new `promos DAY` command lists
the promotions valid on a day, each described by the new
`pricing::describe_promo`.
