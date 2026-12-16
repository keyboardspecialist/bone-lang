Adds a `quote` command so that a customer can be told what an order would
cost before it is invoiced. `quote CUSTOMER DAY (SKU QUANTITY)... (with
CODE)... end` takes the same words as `invoice` and prints the invoice it
would build (lines, tax by category, subtotal, discount, tax and total) with
its due day, but numbers, issues and posts nothing and changes no books. A
quote is refused for the same reasons as an invoice (unknown customer,
product or promotion, an empty order, a bad quantity, a subtotal over the
limit) except the credit limit, which is not checked since nothing is owed
yet; a customer on hold gets no quote, as they get no invoice. To share the
code, the lookup of the customer, the promotions and the order moves out of
`invoice_command` into a helper `prepare_order`, and `build_invoice`'s
product lookup and line pricing move into a helper `price_order`.
`build_invoice` builds the same drafts and fails in the same cases as
before, with `empty_order`, `pricing` and `too_large` only; a customer on
hold is refused when the invoice is issued, as now. Every other command
behaves as before.
