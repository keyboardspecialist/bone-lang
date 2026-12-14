`first_fit_decreasing` returned one load per vehicle in the order the
vehicles were filled (largest first), so a caller holding the fleet as it was
entered could not tell which load belonged to which of its vehicles without
looking every load up by id, and ids are not guaranteed to be unique. This
change lists the loads in the order of the `fleet` argument instead: the load
at position i is the load of `fleet[i]`, and the postcondition now says so.
How parcels are assigned does not change: parcels are still taken heaviest
first and offered to the vehicles in `largest_first` order, so every vehicle
ends up with exactly the parcels it got before, and the unassigned parcels are
the same. Only the position of each load in `Assignment.loads` moves; the
visible test that read loads by position is updated accordingly.
