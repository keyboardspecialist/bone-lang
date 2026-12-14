Customers who receive a second or third late fee on the same invoice have
asked what they owe in fees altogether, and the reminder only showed the fee
of that run. A reminder that charges a fee now states all the late fees
charged on the invoice so far, this one included: `Reminder.fee` carries that
total (it stays zero when the run charges no fee), and `reminder_line`
prints it as `late fees to date 10.00` instead of `fee 5.00`. For a first
fee the amount printed is the same as before; only the wording changes, and
the visible test that pins the line is updated. While here, `run_dunning`
moves the lookup of the fees charged so far and the ordered insertion of a
reminder into two private helpers, `fees_charged` and `place_reminder`; which
invoices get reminders, their order, the levels, the fees charged, and the
dunning state are all unchanged, as are the late fee invoices raised and
their amounts.
