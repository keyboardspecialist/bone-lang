Schedule: do not send a vehicle out so late that its driver's break is missed.

`departure_for` delays the departure until the vehicle would arrive just as
the first window opens. When that window opens after the break deadline (five
hours into the shift) on a shift that needs a break, the vehicle then left
after the deadline, `timeline` had to put the break before the first leg,
past the deadline, and the planned route did not fit the shift even though
leaving earlier and taking the break while waiting at the first stop would.
Now, in exactly that case (the shift needs a break and the old departure is
after the deadline), the vehicle leaves so that it reaches the first stop by
the deadline and with at least the break's length to wait before the window
opens, never before the shift starts; the driver takes the break during that
wait. Every other departure is the same as before: shifts that need no break,
and routes whose old departure is at or before the deadline. A private
`break_due` now computes the deadline minute that `timeline`, `fits_shift`,
`check_route` and `departure_for` use; it is the same minute as before.
