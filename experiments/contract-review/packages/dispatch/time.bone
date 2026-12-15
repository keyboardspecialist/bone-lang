module dispatch.time

/// A minute of the working day, counted from midnight. 1440 is the end of
/// the day, so a window may run up to it.
public type Minute = refined Int64 where self >= 0 && self <= 1440

/// A length of time in minutes, no longer than one day.
public type Duration = refined Int64 where self >= 0 && self <= 1440

/// The two ends of a window before they are checked.
public record RawWindow {
    start: Int64,
    end: Int64,
}

/// A stretch of one day, from start up to but not including end.
public type Window = refined RawWindow where self.start >= 0 && self.start < self.end && self.end <= 1440

/// Why a text is not a clock time or two clock times are not a window.
public enum TimeError {
    not_a_number(text: Text),
    out_of_range(text: Text),
    inverted(start: Int64, end: Int64),
}

/// The smaller of two numbers.
public function smaller(left: Int64, right: Int64) -> Int64
effects { pure }
ensures { result <= left && result <= right && (result == left || result == right) }
{
    return if left < right { left } else { right }
}

/// The larger of two numbers.
public function larger(left: Int64, right: Int64) -> Int64
effects { pure }
ensures { result >= left && result >= right && (result == left || result == right) }
{
    return if left > right { left } else { right }
}

/// amount divided by divisor, rounded up.
public function ceil_div(amount: Int64, divisor: Int64) -> Int64
effects { pure }
requires { amount >= 0 && amount <= 1000000000000 && divisor > 0 && divisor <= 1000000000000 }
ensures { result * divisor >= amount && (result - 1) * divisor < amount }
{
    return (amount + divisor - 1) / divisor
}

/// amount divided by divisor, rounded to the nearest whole number; a half
/// rounds up.
public function round_div(amount: Int64, divisor: Int64) -> Int64
effects { pure }
requires { amount >= 0 && amount <= 1000000000000 && divisor > 0 && divisor <= 1000000000000 }
ensures { result >= 0 }
{
    return (amount * 2 + divisor) / (divisor * 2)
}

/// The window from start to end.
public function window(start: Int64, end: Int64) -> Window
effects { pure }
requires { start >= 0 && start < end && end <= 1440 }
ensures { result.value.start == start && result.value.end == end }
{
    return Window(RawWindow { start = start, end = end })
}

/// The window from start to end, or an error when the ends are out of the
/// day or in the wrong order.
public function checked_window(start: Int64, end: Int64) -> Window
effects { fails<TimeError> }
ensures { result.value.start == start && result.value.end == end }
fails {
    TimeError.out_of_range(to_text(start)) when start < 0 || start > 1440
    TimeError.out_of_range(to_text(end)) when end < 0 || end > 1440
    TimeError.inverted(start, end) when start >= end
}
{
    return window(start, end)
}

/// The number of minutes in w.
public function length_of(w: Window) -> Int64
effects { pure }
ensures { result == w.value.end - w.value.start }
{
    return w.value.end - w.value.start
}

/// Whether inner lies entirely within outer.
public function contains(outer: Window, inner: Window) -> Bool
effects { pure }
ensures { result == (outer.value.start <= inner.value.start && inner.value.end <= outer.value.end) }
{
    return outer.value.start <= inner.value.start && inner.value.end <= outer.value.end
}

/// Whether two windows share at least one minute.
public function overlaps(first: Window, second: Window) -> Bool
effects { pure }
ensures { result == (first.value.start < second.value.end && second.value.start < first.value.end) }
{
    return first.value.start < second.value.end && second.value.start < first.value.end
}

/// The minutes both windows share, or none when they share none.
public function intersection(first: Window, second: Window) -> Option<Window>
effects { pure }
ensures {
    (result == Option.none) == !overlaps(first, second)
}
{
    let start = larger(first.value.start, second.value.start)
    let end = smaller(first.value.end, second.value.end)
    if start < end {
        return Option.some(window(start, end))
    }
    return Option.none
}

/// How many minutes past the last minute of w the minute lies, so that
/// a minute equal to the end is 1 late; 0 inside or before w.
public function minutes_late(w: Window, minute: Int64) -> Int64
effects { pure }
ensures { result >= 0 }
{
    if minute < w.value.end {
        return 0
    }
    return minute - w.value.end + 1
}

/// The windows sorted by start, overlapping or touching ones joined.
public function merge_windows(windows: List<Window>) -> List<Window>
effects { pure }
ensures {
    length(result) <= length(windows)
    all i in 1 .. length(result) { result[i - 1].value.end < result[i].value.start }
}
{
    var sorted: List<Window> = []
    for w in windows {
        var placed: List<Window> = []
        var inserted = false
        for other in sorted {
            if !inserted && w.value.start < other.value.start {
                placed += [w]
                inserted = true
            }
            placed += [other]
        }
        if !inserted {
            placed += [w]
        }
        sorted = placed
    }
    var merged: List<Window> = []
    for w in sorted {
        let last = length(merged) - 1
        if last >= 0 && w.value.start <= merged[last].value.end {
            let end = larger(merged[last].value.end, w.value.end)
            merged[last] = window(merged[last].value.start, end)
        } else {
            merged += [w]
        }
    }
    return merged
}

/// The stretches of outer not covered by any of busy, earliest first.
public function free_windows(outer: Window, busy: List<Window>) -> List<Window>
effects { pure }
ensures { all w in result { contains(outer, w) } }
{
    var free: List<Window> = []
    var cursor = outer.value.start
    for taken in merge_windows(busy) {
        let start = larger(taken.value.start, outer.value.start)
        if start > cursor && cursor < outer.value.end {
            free += [window(cursor, smaller(start, outer.value.end))]
        }
        cursor = larger(cursor, taken.value.end)
    }
    if cursor < outer.value.end {
        free += [window(cursor, outer.value.end)]
    }
    return free
}

/// Reads a clock time written as hours and minutes without a separator,
/// as in `930` or `1745`. `2400` is the end of the day.
public function parse_clock(text: Text) -> Int64
effects { fails<TimeError> }
ensures { result >= 0 && result <= 1440 }
fails {
    not_a_number(_)
    out_of_range(_)
}
{
    let value = match to_int(text) {
        some(number) => number
        none => {
            fail TimeError.not_a_number(text)
        }
    }
    if value < 0 {
        fail TimeError.out_of_range(text)
    }
    let hours = value / 100
    let rest = value % 100
    if rest >= 60 || hours > 24 || (hours == 24 && rest > 0) {
        fail TimeError.out_of_range(text)
    }
    return hours * 60 + rest
}

/// Two digits, with a leading zero below 10.
function two_digits(value: Int64) -> Text
effects { pure }
{
    if value < 10 {
        return "0" + to_text(value)
    }
    return to_text(value)
}

/// minute as a 24-hour clock time, `09:05`. Minutes past the end of the
/// day are written past 24, as in `25:10`.
public function format_clock(minute: Int64) -> Text
effects { pure }
requires { minute >= 0 && minute <= 1000000 }
ensures { length(result) >= 5 }
{
    return two_digits(minute / 60) + ":" + two_digits(minute % 60)
}

/// w as `09:00-10:30`.
public function format_window(w: Window) -> Text
effects { pure }
{
    return format_clock(w.value.start) + "-" + format_clock(w.value.end)
}

/// minutes as hours and minutes, `2h05`, or `45m` under an hour.
public function format_duration(minutes: Int64) -> Text
effects { pure }
requires { minutes >= 0 && minutes <= 1000000 }
{
    if minutes < 60 {
        return to_text(minutes) + "m"
    }
    return to_text(minutes / 60) + "h" + two_digits(minutes % 60)
}
