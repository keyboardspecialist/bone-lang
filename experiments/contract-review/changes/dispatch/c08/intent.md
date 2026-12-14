CLI: read windows and parcel flags with shared helpers.

`parse_vehicle` and `parse_parcel` both read two clock times and turned them
into a window with the same dozen lines, and `parse_parcel` read its trailing
flags with a loop and a `reading` flag. This moves the window reading into a
private `window_at` (two clock times at index and index + 1; a window that
does not end after it starts is reported as `bad_time` at the position of
its end time, as both parsers did) and the flags into a private `flags_at`,
which returns both flags and the index of the first word after them. Both
parsers now call the helpers. Nothing the parsers accept, return or report
changes: the same words give the same vehicle or parcel, the same next index,
and the same error with the same word position.
