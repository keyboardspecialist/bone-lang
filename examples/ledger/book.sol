module ledger.book

/// Why a list of arguments is not a ledger. Positions count arguments from 1.
public enum LedgerError {
    unpaired(count: Int64),
    missing_name(position: Int64),
    number_as_name(position: Int64, text: Text),
    bad_amount(position: Int64, text: Text),
    bad_limit(text: Text),
}

/// One line of the ledger: a name and a signed amount in cents.
public record Entry {
    name: Text,
    amount: Int64,
}

/// Reads alternating name and amount arguments: `alice 1250 bob -300`.
/// A name is not empty and not itself a number (which usually means a name
/// and an amount were swapped); an amount is a whole number of cents.
public function parse_entries(arguments: List<Text>) -> List<Entry>
effects { fails<LedgerError> }
ensures {
    length(result) * 2 == length(arguments)
    all index in 0 .. length(result) { result[index].name == arguments[2 * index] }
    all entry in result { length(entry.name) > 0 }
}
fails {
    LedgerError.unpaired(length(arguments)) when length(arguments) % 2 != 0
    missing_name(_)
    number_as_name(_, _)
    bad_amount(_, _)
}
{
    var entries: List<Entry> = []
    for pair in 0 .. length(arguments) / 2 {
        let name = arguments[2 * pair]
        let amount_text = arguments[2 * pair + 1]
        if length(name) == 0 {
            fail LedgerError.missing_name(2 * pair + 1)
        }
        if to_int(name) != Option.none {
            fail LedgerError.number_as_name(2 * pair + 1, name)
        }
        let amount = match to_int(amount_text) {
            some(value) => value
            none => {
                fail LedgerError.bad_amount(2 * pair + 2, amount_text)
            }
        }
        entries += [Entry { name = name, amount = amount }]
    }
    return entries
}

/// The optional `limit` setting: none when it is not set, else the number of
/// cents a name's total may reach before it is reported as over the limit.
public function parse_limit(setting: Option<Text>) -> Option<Int64>
effects { fails<LedgerError> }
fails { bad_limit(_) }
{
    return match setting {
        none => Option.none
        some(text) => match to_int(text) {
            some(cents) => Option.some(cents)
            none => {
                fail LedgerError.bad_limit(text)
            }
        }
    }
}

/// Each name's total, in the order the names first appear. Nothing is lost
/// or invented: the totals add up to the sum of all the entries.
public function totals(entries: List<Entry>) -> Map<Text, Int64>
effects { pure }
ensures {
    length(result) <= length(entries)
    all entry in entries { get(result, entry.name) != Option.none }
    sum(_, total) in result { total } == sum entry in entries { entry.amount }
}
{
    var by_name: Map<Text, Int64> = [:]
    for entry in entries {
        match get(by_name, entry.name) {
            some(total) => { by_name[entry.name] = total + entry.amount }
            none => { by_name[entry.name] = entry.amount }
        }
    }
    return by_name
}

/// Whether each name is no later in the alphabet than the next.
public function sorted(names: List<Text>) -> Bool
effects { pure }
{
    return all index in 1 .. length(names) { names[index - 1] <= names[index] }
}

/// names in alphabetical (Unicode code point) order, by insertion.
public function alphabetical(names: List<Text>) -> List<Text>
effects { pure }
ensures {
    sorted(result)
    length(result) == length(names)
    all name in names { any other in result { other == name } }
}
{
    var ordered: List<Text> = []
    for name in names {
        var placed: List<Text> = []
        var inserted = false
        for other in ordered {
            if !inserted && name < other {
                placed += [name]
                inserted = true
            }
            placed += [other]
        }
        if !inserted {
            placed += [name]
        }
        ordered = placed
    }
    return ordered
}

/// cents as dollars and cents: 1250 is `12.50`, -5 is `-0.05`.
public function format_cents(cents: Int64) -> Text
effects { pure }
ensures { length(result) >= 4 }
{
    // Negating the quotient and remainder, not cents itself, cannot overflow.
    var sign = ""
    var dollars = cents / 100
    var remainder = cents % 100
    if cents < 0 {
        sign = "-"
        dollars = 0 - dollars
        remainder = 0 - remainder
    }
    var digits = to_text(remainder)
    if remainder < 10 {
        digits = "0" + digits
    }
    return sign + to_text(dollars) + "." + digits
}

/// The length of the longest text, or 0 for none.
public function widest(texts: List<Text>) -> Int64
effects { pure }
ensures {
    all text in texts { length(text) <= result }
    result == 0 || any text in texts { length(text) == result }
}
{
    var width = 0
    for text in texts {
        if length(text) > width {
            width = length(text)
        }
    }
    return width
}

/// text followed by spaces up to width characters.
public function pad_right(text: Text, width: Int64) -> Text
effects { pure }
ensures { length(result) >= width && length(result) >= length(text) }
{
    var padded = text
    for _ in length(text) .. width {
        padded += " "
    }
    return padded
}

/// Spaces up to width characters followed by text.
public function pad_left(text: Text, width: Int64) -> Text
effects { pure }
ensures { length(result) >= width && length(result) >= length(text) }
{
    var padded = text
    for _ in length(text) .. width {
        padded = " " + padded
    }
    return padded
}

/// The report: one line per name in first-seen order, with its total and a
/// mark when it is over limit, then the overall total and the names in
/// alphabetical order.
public function report(entries: List<Entry>, limit: Option<Int64>) -> List<Text>
effects { pure }
ensures { length(result) == length(totals(entries)) + 2 }
{
    let by_name = totals(entries)
    let names = keys(by_name)
    var amounts: List<Text> = []
    for (_, total) in by_name {
        amounts += [format_cents(total)]
    }
    let name_width = widest(names)
    let amount_width = widest(amounts)
    var lines: List<Text> = []
    for index in 0 .. length(names) {
        var line = pad_right(names[index], name_width) + "  " + pad_left(amounts[index], amount_width)
        match limit {
            some(cents) => {
                if by_name[names[index]] > cents {
                    line += "  over limit"
                }
            }
            none => {}
        }
        lines += [line]
    }
    let grand_total = sum entry in entries { entry.amount }
    var summary = "total " + format_cents(grand_total) + " from " + to_text(length(entries)) + " entries"
    match limit {
        some(cents) => {
            let over = count(_, total) in by_name { total > cents }
            summary += ", " + to_text(over) + " over the limit of " + format_cents(cents)
        }
        none => {}
    }
    lines += [summary]
    var order = "alphabetical:"
    for name in alphabetical(names) {
        order += " " + name
    }
    lines += [order]
    return lines
}
