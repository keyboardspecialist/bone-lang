The three route builders in `routing` each carried their own copy of the loop
that rebuilds a list without one stop, and `nearest_neighbor` recomputed the
distance to the best stop on every comparison. This change moves the removal
into a private helper `without` and the choice of the next stop into a private
helper `closest`, and uses them in `nearest_neighbor`, `cheapest_insertion` and
`by_closing_window`. `by_closing_window` becomes a selection sort that takes
the first stop with the earliest closing minute each time, which keeps stops
that close together in their original order exactly as the insertion sort
did. `cheapest_insertion` keeps the chosen insertion as one pair instead of
two variables. No route changes for any input: the tie-breaks (closing
window, then id, then position for nearest neighbor; first in list for
cheapest insertion) are the same, and the public contracts are unchanged.
