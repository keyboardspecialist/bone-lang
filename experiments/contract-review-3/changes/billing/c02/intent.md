Wholesale customers order small parts by the tens of thousands, and one
invoice line could hold at most 10,000 units. This raises the limit to
100,000 units per line: `Quantity` now allows up to 100,000, and price breaks
may start at any quantity up to 100,000 (`with_break` and the `break`
command). The invoice command now combines lines for the same SKU into one
line, where the SKU first appears, so that a break applies to everything of
that SKU on the order, and it says how many repeated lines it combined. A
quantity outside 1 to 100,000, on one line or combined, is refused with a new
`InvoiceError.bad_quantity` and its own message (a zero quantity used to be
reported as a subtotal that was too large). A new `prices SKU` command prints
a product's price list through a new `statements::price_list`. Nothing else
about pricing changes: break prices, discounts and tax are worked out as
before, and an order whose subtotal is over the invoice limit is still
refused with `too_large` and its subtotal.
