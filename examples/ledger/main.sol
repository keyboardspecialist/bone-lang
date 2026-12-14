module ledger.main

use ledger.book.LedgerError
use ledger.book.parse_entries
use ledger.book.parse_limit
use ledger.book.report

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Arguments {
    function count() -> Int64 effects { process.arguments.count<Self> }
    function get(index: Int64) -> Option<Text> effects { process.arguments.get<Self> }
}

capability Configuration {
    function read(key: Text) -> Option<Text> effects { configuration.read<Self> }
}

/// What to print for input that is not a ledger.
function explain(error: LedgerError) -> Text
effects { pure }
{
    return match error {
        unpaired(count) => "expected name and amount pairs, but got " + to_text(count) + " arguments"
        missing_name(position) => "argument " + to_text(position) + " is an empty name"
        number_as_name(position, text) => "argument " + to_text(position) + " should be a name, not the number " + text
        bad_amount(position, text) => "argument " + to_text(position) + " should be an amount in cents, not \"" + text + "\""
        bad_limit(text) => "the limit setting should be an amount in cents, not \"" + text + "\""
    }
}

/// Prints the ledger report for alternating name and amount arguments, and
/// returns 0; for bad input prints why and returns 2.
@entry
public function launch(
    console: capability Console,
    arguments: capability Arguments,
    configuration: capability Configuration,
) -> Int64
effects {
    console.write<console>
    process.arguments.count<arguments>
    process.arguments.get<arguments>
    configuration.read<configuration>
}
{
    var words: List<Text> = []
    for index in 0 .. arguments.count() {
        match arguments.get(index) {
            some(text) => { words += [text] }
            none => {}
        }
    }
    let entries = try parse_entries(words) recover {
        error: LedgerError => {
            console.write("error: " + explain(error) + "\n")
            return 2
        }
    }
    let limit = try parse_limit(configuration.read("limit")) recover {
        error: LedgerError => {
            console.write("error: " + explain(error) + "\n")
            return 2
        }
    }
    for line in report(entries, limit) {
        console.write(line + "\n")
    }
    return 0
}
