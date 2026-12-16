A dunning run raises a separate late fee invoice for every overdue invoice
it charges, so a customer with three overdue invoices gets three fee
invoices of a few dollars each on the same day, each needing its own
payment and its own line on the statement. This change raises one late fee
invoice per customer per dunning run, with one `LATE-FEE` line for each fee
(described, as before, as `late fee on INV-...`), built by the new
`invoices::fee_invoice_for`; `fee_invoice` still makes the one-fee invoice
and now builds it the same way. `is_fee_invoice` accordingly recognizes an
invoice whose lines are all late fees, so dunning still never reminds of or
charges a fee on a fee invoice. `dun` prints the reminders exactly as before,
then a `raised ...` line for each fee invoice, in the order its customer was
first reminded, with the fees in reminder order, and then a summary line
(new `statements::dunning_summary`); it posts one ledger entry per fee
invoice. Which invoices are reminded and charged, every fee
amount, the dunning state and the receivable and late fee totals in the
ledger do not change; only the number of fee invoices and therefore the
numbers of later invoices do.
