module booking.time

/// A stretch of one day in minutes after midnight, from start up to but not
/// including end.
public record Span {
    start: Int64,
    end: Int64,
}

/// Why a text is not a clock time.
public enum ClockError {
    not_a_number(text: Text),
    out_of_range(text: Text),
}

/// Whether span starts before it ends and lies within one day.
public function valid_span(span: Span) -> Bool
effects { pure }
{
    return span.start >= 0 && span.start < span.end && span.end <= 1440
}

/// The length of span in minutes.
public function minutes(span: Span) -> Int64
effects { pure }
ensures { result == span.end - span.start }
{
    return span.end - span.start
}

/// Whether two spans share at least one minute.
public function overlaps(first: Span, second: Span) -> Bool
effects { pure }
ensures { result == (first.start < second.end && second.start < first.end) }
{
    return first.start < second.end && second.start < first.end
}

/// Whether inner lies entirely within outer.
public function within(outer: Span, inner: Span) -> Bool
effects { pure }
ensures { result == (outer.start <= inner.start && inner.end <= outer.end) }
{
    return outer.start <= inner.start && inner.end <= outer.end
}

/// Reads a clock time written as hours and minutes without a separator, as
/// in `930` or `1745`, and returns the minutes after midnight. `2400` is the
/// end of the day.
public function parse_clock(text: Text) -> Int64
effects { fails<ClockError> }
ensures { result >= 0 && result <= 1440 }
fails {
    not_a_number(_)
    out_of_range(_)
}
{
    let value = match to_int(text) {
        some(number) => number
        none => {
            fail ClockError.not_a_number(text)
        }
    }
    let hours = value / 100
    let rest = value % 100
    let hour_in_day = value >= 0 && hours <= 24
    let minute_in_hour = rest <= 60 && (hours < 24 || rest == 0)
    if !hour_in_day || !minute_in_hour {
        fail ClockError.out_of_range(text)
    }
    return hours * 60 + rest
}

/// minute as a 24-hour clock time, `09:05`.
public function format_clock(minute: Int64) -> Text
effects { pure }
requires { minute >= 0 && minute <= 1440 }
ensures { length(result) == 5 }
{
    let hours = minute / 60
    let rest = minute % 60
    var text = ""
    if hours < 10 {
        text += "0"
    }
    text += to_text(hours) + ":"
    if rest < 10 {
        text += "0"
    }
    return text + to_text(rest)
}

/// span as `09:00-10:30`.
public function format_span(span: Span) -> Text
effects { pure }
requires { valid_span(span) }
{
    return format_clock(span.start) + "-" + format_clock(span.end)
}
