module billing.cli

use billing.commands.ParseError
use billing.commands.run_script

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Arguments {
    function count() -> Int64 effects { process.arguments.count<Self> }
    function get(index: Int64) -> Option<Text> effects { process.arguments.get<Self> }
}

/// What to print for arguments that are not a list of commands.
public function explain(error: ParseError) -> Text
effects { pure }
{
    return match error {
        unknown_command(position, text) => "argument " + to_text(position) + ": no command " + text
        missing_value(position) => "argument " + to_text(position) + " is missing"
        bad_number(position, text) => "argument " + to_text(position) + " should be a whole number, not " + text
        bad_choice(position, text) => "argument " + to_text(position) + " is not one of the choices: " + text
        unterminated(position) => "the invoice at argument " + to_text(position) + " has no end"
    }
}

/// Reads every argument.
function read_words(arguments: capability Arguments) -> List<Text>
effects {
    process.arguments.count<arguments>
    process.arguments.get<arguments>
}
{
    var words: List<Text> = []
    for index in 0 .. arguments.count() {
        match arguments.get(index) {
            some(text) => { words += [text] }
            none => {}
        }
    }
    return words
}

/// Runs the billing commands given as arguments and prints what each one
/// said. Returns 0, or 2 when the arguments are not a list of commands.
@entry
public function launch(console: capability Console, arguments: capability Arguments) -> Int64
effects {
    console.write<console>
    process.arguments.count<arguments>
    process.arguments.get<arguments>
}
{
    let words = read_words(arguments)
    if length(words) == 0 {
        console.write("usage: billing COMMAND...\n")
        return 2
    }
    let lines = try run_script(words) recover {
        error: ParseError => {
            console.write("error: " + explain(error) + "\n")
            return 2
        }
    }
    for line in lines {
        console.write(line + "\n")
    }
    return 0
}
