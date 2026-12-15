module billing.change_tests

use billing.collections.Level
use billing.collections.Reminder
use billing.commands.ParseError
use billing.commands.run_script
use billing.money.Cents
use billing.statements.reminder_line

function script(words: List<Text>) -> List<Text>
effects { pure }
{
    let setup = ["customer", "acme", "CA", "1000000", "30", "taxable", "product", "WID", "standard", "2500", "invoice", "acme", "1", "WID", "4", "end"]
    return try run_script(setup + words) recover {
        out: List<Text> => out
        ParseError => []
    }
}

test "a reminder line states the late fees so far" {
    let reminder = Reminder { invoice = 3, customer = "acme", level = Level.firm, days_overdue = 39, balance = 10_725, fee = Cents(1_000) }
    reminder_line(reminder) == "remind acme INV-000003 firm 39 days, balance 107.25, late fees to date 10.00"
}

test "a reminder without a fee says nothing of fees" {
    let reminder = Reminder { invoice = 3, customer = "acme", level = Level.firm, days_overdue = 20, balance = 2_059, fee = Cents(0) }
    reminder_line(reminder) == "remind acme INV-000003 firm 20 days, balance 20.59"
}

test "the second fee is reported with the first and billed alone" {
    let out = script(["dun", "40", "dun", "70", "show", "3", "trial"])
    out[3] == "remind acme INV-000001 friendly 9 days, balance 107.25, late fees to date 5.00" && out[4] == "remind acme INV-000001 firm 39 days, balance 107.25, late fees to date 10.00" && out[length(out) - 2] == "late-fees               0.00       10.00" && any line in out { line == "  total 5.00" } && !any line in out { line == "  total 10.00" }
}

test "a fee reaching the cap is billed for what it adds" {
    let out = script(["dun", "40", "dun", "70", "dun", "100", "trial"])
    out[5] == "remind acme INV-000001 final 69 days, balance 107.25, late fees to date 10.72" && out[length(out) - 1] == "total                 117.97      117.97"
}
