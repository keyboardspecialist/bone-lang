module app

use coin.label
use ledger.book.{Book, total}
use money.coin.{Describe, Money}

public record Receipt {
    amount: Money,
}

/// The root package may implement a dependency's trait for its own type.
implementation Describe for Receipt {
    function describe(self: Self) -> Text effects { pure } {
        return "receipt for " + self.amount.describe()
    }
}

function render<T: Describe>(value: T) -> Text effects { pure } {
    return value.describe()
}

test "the root package's test" total(Book { entries = [Money { cents = 2 }] }).cents == 2

@entry
public function main(console: capability Console, cents: List<Int64>) -> Int64
effects { console.write<console> } {
    var entries: List<Money> = []
    for amount in cents {
        entries += [Money { cents = amount }]
    }
    let sum = total(Book { entries = entries })
    console.write(label() + render(sum) + "\n")
    console.write(render(Receipt { amount = sum }) + "\n")
    return 0
}
