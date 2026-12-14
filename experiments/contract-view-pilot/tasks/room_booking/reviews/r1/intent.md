Rewrite `free_spans` to compute the gaps between consecutive bookings of the
room, with the opening and closing times as the outer edges, instead of
moving a cursor through the day. For any calendar built with `new_calendar`
and `book`, it must return the same spans as before.
