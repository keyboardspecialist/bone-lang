module booking.calendar

use booking.time.Span
use booking.time.minutes
use booking.time.overlaps
use booking.time.valid_span
use booking.time.within

/// One booking of a room.
public record Booking {
    id: Int64,
    room: Text,
    span: Span,
    holder: Text,
}

/// The rooms with their opening hours, and the bookings made so far.
public record Calendar {
    hours: Map<Text, Span>,
    bookings: List<Booking>,
    next_id: Int64,
}

/// Why a booking cannot be made or cancelled.
public enum BookingError {
    unknown_room(room: Text),
    too_short(minutes: Int64),
    outside_hours(room: Text),
    conflict(id: Int64),
    not_found(id: Int64),
}

/// The shortest booking allowed, in minutes.
public function shortest_booking() -> Int64
effects { pure }
ensures { result > 0 }
{
    return 15
}

/// A calendar with no bookings for rooms open during the given hours.
public function new_calendar(hours: Map<Text, Span>) -> Calendar
effects { pure }
requires { all (_, span) in hours { valid_span(span) } }
ensures {
    result.hours == hours
    length(result.bookings) == 0
}
{
    return Calendar { hours = hours, bookings = [], next_id = 1 }
}

/// Books span in room for holder and returns the id of the new booking.
public function book(calendar: inout Calendar, room: Text, span: Span, holder: Text) -> Int64
effects { fails<BookingError> }
requires { valid_span(span) }
ensures {
    length(calendar.bookings) == length(old(calendar.bookings)) + 1
    any booking in calendar.bookings { booking.id == result && booking.room == room && booking.span == span }
}
fails {
    BookingError.unknown_room(room) when get(calendar.hours, room) == Option.none
    BookingError.too_short(minutes(span)) when minutes(span) < shortest_booking()
    BookingError.outside_hours(room) when !within(calendar.hours[room], span)
    conflict(_)
}
{
    for booking in calendar.bookings {
        if booking.room == room && overlaps(booking.span, span) {
            fail BookingError.conflict(booking.id)
        }
    }
    let id = calendar.next_id
    calendar.bookings += [Booking { id = id, room = room, span = span, holder = holder }]
    calendar.next_id += 1
    return id
}

/// Cancels the booking with id and returns it.
public function cancel(calendar: inout Calendar, id: Int64) -> Booking
effects { fails<BookingError> }
ensures {
    result.id == id
    length(calendar.bookings) == length(old(calendar.bookings)) - 1
}
fails { BookingError.not_found(id) when all booking in calendar.bookings { booking.id != id } }
{
    var kept: List<Booking> = []
    var removed = calendar.bookings[0]
    for booking in calendar.bookings {
        if booking.id == id {
            removed = booking
        } else {
            kept += [booking]
        }
    }
    calendar.bookings = kept
    return removed
}

/// Moves the booking with id to span, in the same room. The booking keeps its
/// id, its holder and its position; no other booking changes.
public function reschedule(calendar: inout Calendar, id: Int64, span: Span) -> ()
effects { fails<BookingError> }
requires { valid_span(span) }
ensures {
    length(calendar.bookings) == length(old(calendar.bookings))
    all index in 0 .. length(calendar.bookings) { calendar.bookings[index].id == old(calendar.bookings)[index].id && calendar.bookings[index].holder == old(calendar.bookings)[index].holder && calendar.bookings[index].room == old(calendar.bookings)[index].room }
    any booking in calendar.bookings { booking.id == id && booking.span == span }
}
fails {
    BookingError.not_found(id) when all booking in calendar.bookings { booking.id != id }
    BookingError.too_short(minutes(span)) when minutes(span) < shortest_booking()
    outside_hours(_)
    conflict(_)
}
{
    var position = 0
    for index in 0 .. length(calendar.bookings) {
        if calendar.bookings[index].id == id {
            position = index
        }
    }
    let room = calendar.bookings[position].room
    if !within(calendar.hours[room], span) {
        fail BookingError.outside_hours(room)
    }
    for booking in calendar.bookings {
        if booking.id != id && booking.room == room && overlaps(booking.span, span) {
            fail BookingError.conflict(booking.id)
        }
    }
    calendar.bookings[position].span = span
}

/// The bookings of room, earliest first.
public function schedule(calendar: Calendar, room: Text) -> List<Booking>
effects { pure }
ensures {
    all booking in result { booking.room == room }
    all index in 1 .. length(result) { result[index - 1].span.start <= result[index].span.start }
}
{
    var ordered: List<Booking> = []
    for booking in calendar.bookings {
        if booking.room == room {
            var placed: List<Booking> = []
            var inserted = false
            for other in ordered {
                if !inserted && booking.span.start < other.span.start {
                    placed += [booking]
                    inserted = true
                }
                placed += [other]
            }
            if !inserted {
                placed += [booking]
            }
            ordered = placed
        }
    }
    return ordered
}

/// The free stretches of room's opening hours that last at least
/// min_minutes, earliest first.
public function free_spans(calendar: Calendar, room: Text, min_minutes: Int64) -> List<Span>
effects { pure }
requires {
    min_minutes > 0
    get(calendar.hours, room) != Option.none
}
ensures { all span in result { minutes(span) >= min_minutes } }
{
    let hours = calendar.hours[room]
    var free: List<Span> = []
    var cursor = hours.start
    for booking in schedule(calendar, room) {
        if booking.span.start - cursor >= min_minutes {
            free += [Span { start = cursor, end = booking.span.start }]
        }
        if booking.span.end > cursor {
            cursor = booking.span.end
        }
    }
    if hours.end - cursor >= min_minutes {
        free += [Span { start = cursor, end = hours.end }]
    }
    return free
}

/// The share of room's opening hours that is booked, as a whole percentage.
public function utilization(calendar: Calendar, room: Text) -> Int64
effects { pure }
requires { get(calendar.hours, room) != Option.none }
{
    let open = minutes(calendar.hours[room])
    let booked = sum booking in calendar.bookings { if booking.room == room { minutes(booking.span) } else { 0 } }
    return (booked * 100 + open / 2) / open
}
