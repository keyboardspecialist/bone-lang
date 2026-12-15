module billing.change_tests

use billing.commands.Command
use billing.commands.ParseError
use billing.commands.parse_commands
use billing.commands.run_script

function run(words: List<Text>) -> List<Text>
effects { pure }
{
    return try run_script(words) recover {
        out: List<Text> => out
        ParseError => ["parse error"]
    }
}

function setup() -> List<Text>
effects { pure }
{
    return ["customer", "acme", "CA", "1000000", "30", "taxable", "product", "WID", "standard", "2500", "invoice", "acme", "1", "WID", "4", "end"]
}

test "balance parses with its customer" {
    let commands = try parse_commands(["balance", "acme", "trial"])
    commands == [Command.balance("acme"), Command.trial]
}

test "balance without a customer is missing a value" {
    try parse_commands(["trial", "balance"]) recover { found: List<Command> => false, missing_value(position) => position == 3, ParseError => false }
}

test "balance of one open invoice" {
    run(setup() + ["balance", "acme"])[3] == "balance acme: owes 107.25 on 1 open invoice, oldest due day 31, credit 0.00, net due 107.25"
}

test "balance of several open invoices names the oldest due day" {
    let out = run(setup() + ["invoice", "acme", "5", "WID", "1", "end", "invoice", "acme", "0", "WID", "1", "end", "balance", "acme"])
    out[5] == "balance acme: owes 160.87 on 3 open invoices, oldest due day 30, credit 0.00, net due 160.87"
}

test "balance after an overpayment shows the credit" {
    let out = run(setup() + ["pay", "acme", "20000", "3", "balance", "acme"])
    out[4] == "balance acme: nothing owed, credit 92.75"
}

test "balance after a part payment" {
    let out = run(setup() + ["pay", "acme", "725", "3", "balance", "acme"])
    out[4] == "balance acme: owes 100.00 on 1 open invoice, oldest due day 31, credit 0.00, net due 100.00"
}

test "balance of an unknown customer is rejected and changes nothing" {
    let out = run(setup() + ["balance", "zed", "trial"])
    out[3] == "rejected balance: no customer zed" && out[length(out) - 1] == "total                 107.25      107.25"
}

test "other commands are parsed as before" {
    let commands = try parse_commands(["statement", "acme", "4", "hold", "acme", "trial"])
    commands == [Command.statement("acme", 4), Command.hold("acme", true), Command.trial]
}
