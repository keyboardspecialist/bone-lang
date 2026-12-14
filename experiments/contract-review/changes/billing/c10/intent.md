Adds a `balance CUSTOMER` command for answering "what does this customer owe
right now?" without printing a whole statement. It prints one line: the sum
of the customer's open invoice balances, how many open invoices there are,
the due day of the one that falls due first, the credit the customer holds,
and the net due (what they owe less that credit, never below zero), as in
`balance acme: owes 115.42 on 2 open invoices, oldest due day 40, credit
0.00, net due 115.42`. A customer with no open invoices gets
`balance zed: nothing owed, credit 27.50`, and an unknown customer is
rejected with the usual `no customer` message. The command needs no day,
since nothing in it depends on one. The line is built by a new
`statements::balance_line`; `Command` gains the `balance` variant, and
`parse_commands` and `execute` handle it. The command only reads the books,
and every other command parses and runs exactly as before.
