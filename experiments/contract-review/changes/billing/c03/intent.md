Customers renegotiate their terms, and until now the only way to change them
was to recreate the customer. This adds two operations to
`billing.customers`: `set_terms`, which gives an existing customer new payment
terms, and `set_credit_limit`, which gives one a new credit limit. Both fail
with `unknown` for a customer that is not in the directory, keep the
directory's keys and order, and leave every other field of the customer as it
was; invoices already issued keep their due days. `set_terms` refuses terms
outside 0 to 120 days with `bad_terms`, the same rule `new_customer` applies,
and the range check is now shared by both so that it is written once.
`new_customer` behaves as before and its contract is unchanged: it fails with
`bad_terms` exactly when the terms are outside 0 to 120 days.
