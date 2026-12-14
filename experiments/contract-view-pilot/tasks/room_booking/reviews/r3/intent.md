Strengthen the contract of `cancel` so that callers can rely on what it
does to the calendar: afterwards no booking has the cancelled id, and every
other booking is still there. `cancel` itself must not change.
