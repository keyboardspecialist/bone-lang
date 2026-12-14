The postcondition of `allocate` walks every result and the whole stock on
each call, which is slow for large order books. Drop the clauses that are
expensive to check, but keep the guarantees callers rely on: there is one
result per order, and no line is allocated a negative amount or more than it
requested. The allocation itself must not change.
