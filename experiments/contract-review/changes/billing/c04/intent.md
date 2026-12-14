Fixes how stacked promotions check their minimum. `PromoRecord.min_subtotal`
is documented as the smallest subtotal after the volume discount that a
promotion applies to, but `order_discount` checked each promotion against
what was left after the promotions before it as well, so whether a "10% off
orders over 100.00" code applied depended on where it stood in the list and
on what the other codes had already taken. Now every promotion's minimum (and
its validity on the day) is checked against the subtotal after the volume
discount. What each promotion takes is unchanged: still taken in order from
what the earlier promotions left, with percentages rounded half up, and the
cap still cuts the promotions first. The promotion loop and the cap move into
two private helpers, `promotions_off` and `capped_discount`. Orders with one
promotion or none, and stacked orders where every minimum was already met,
get exactly the discount they got before; the public contracts are the same.
