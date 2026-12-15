Returned goods are credited by hand today: the clerk works out the returned
units' share of the line and its tax and types it into `credit`. This adds a
`return NUMBER SKU QUANTITY DAY` command and `invoices::return_goods`, which
credit the returned units' share of the line's net amount and of the line's
tax (each rounded half up), with that tax share as the credit note's tax
part, and post the note like any other credit note. A return is refused when
the invoice has no line for the SKU (`not_on_invoice`), when more units are
returned than the line was for (`over_returned`), and otherwise for the same
reasons as a credit note of the same amount. Returns are not counted per
line; the balance left to pay is what limits them. To share those last
checks, `credit_invoice` now checks the amount through a new private
`check_creditable` and builds the invoice and the note in a new private
`with_credit_note`, which `return_goods` uses as well. Credit notes do not
change: the same amounts and tax parts are credited, the same credit notes
are refused for the same reasons with the same messages, and payments are
not touched.
