Customers close to their credit limit have been refused new orders because of
a late fee: a late fee invoice counts toward what the customer owes, so a 5.00
fee can push them over the limit although nothing they bought is unpaid
beyond it. This change keeps late fees out of the credit check: when an
invoice is issued, the customer's limit is checked against what they owe on
open invoices for goods only, and open late fee invoices no longer count.
Late fees are still owed, aged, dunned, paid and credited exactly as before.
To make the split visible, a new `account CUSTOMER DAY` command prints the
customer's credit position (owed for goods, owed in late fees, credit limit,
what may still be invoiced, from the new `customers::available_credit`, and
credit on account), and a customer statement gets a `late fees included`
line when open late fees are part of what is due. Nothing else changes:
payments and credit on account are applied to open invoices as before, late
fee invoices included, and aging, dunning, the ledger and statements of
customers without open late fees give the same results as before.
