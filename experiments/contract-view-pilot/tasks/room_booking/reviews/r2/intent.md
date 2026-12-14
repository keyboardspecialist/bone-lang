`utilization` stops the program with a precondition violation when it is
asked about a room the calendar does not know. Make it return 0 for such a
room instead, so that callers can ask about any room. It must stay pure, so
that existing callers keep working unchanged.
