When a customer pays less than they owe, the payment should settle what
they bought before it settles late fees, so that what stays open is fee
income rather than receivables for goods. Until now a late fee invoice,
which falls due the day it is raised, often came first in the oldest-first
order and took the payment ahead of the older goods invoice it was charged
on. `allocate_payment` with `oldest_first` now pays open invoices for goods
first and late fee invoices after them, each group in the existing due-day
order; a new private helper, `payment_order`, builds that list. The loop
over the targets now stops as soon as the payment is used up. Using held
credit (`apply_credit`) follows the same order, since it allocates through
`allocate_payment`. `exact_then_oldest` still pays an invoice whose balance
equals the payment alone, fee invoices included, and falls back to the new
order otherwise. Customers without late fee invoices are allocated exactly as
before, and the public contracts are unchanged.
