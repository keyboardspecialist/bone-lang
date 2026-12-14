Reject an order whose id is empty text, which the command line can produce,
with a new error `OrderError.blank_id`. The check comes before every other
check of that order, and the command line explains the new error. Orders
with ids are validated and allocated exactly as before.
