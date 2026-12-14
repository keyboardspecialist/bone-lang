`free_windows` first merged the busy windows into a new list and then walked
that list, although its cursor already skips busy time that overlaps or
touches what came before; merging first only cost an extra pass and list.
This change pulls the stable sort by start out of `merge_windows` into a
private helper `by_start`, and has `free_windows` walk the sorted busy windows
directly. `merge_windows` now keeps the window being built in two variables
and appends it when the next window starts after it ends, instead of
rewriting the last element of the result. No result changes: both functions
return the same windows for every input, and their contracts are the same.
