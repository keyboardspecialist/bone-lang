Reports: tidy the padding helpers and the day summary.

`pad_left` and `pad_right` each had their own counting loop; both now use a
private `spaces` helper. `route_line` is reorganized around a new private
`fill_note`, which gives the ` full N%` part of a route's summary line (empty
when the assignment holds no load for the vehicle, one note per vehicle of
that id within capacity, as before). `day_summary` now computes its stop,
on-time and lateness totals with `sum` over the routes instead of
accumulating them in the loop that writes the route lines, and builds the
status line with `join_words`. This is a pure cleanup: every padded text,
manifest line, quote line and summary line is the same as before for every
input, and no contract changes.
