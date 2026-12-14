`apply_payment` and `credit_invoice` in `billing.invoices` each added their
amount to the invoice and then worked out its status by hand, in two slightly
different ways. This moves both into one private helper, `settle`, which adds
a payment and a credit to an invoice and sets the status that follows: paid
once payments and credits together reach the total, otherwise part-paid after
a payment, and unchanged after a credit note alone. `credit_invoice` also
reads the invoice's tax once instead of copying all its fields first. No
result changes: payments, credit notes, the tax part of a credit note and
every status come out as before, including invoices settled partly by
payments and partly by credit notes, and the public contracts are the same.
