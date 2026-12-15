module book

use cash.coin.{Money, add}

public record Book {
    entries: List<Money>,
}

public function total(book: Book) -> Money effects { pure } {
    var sum = Money { cents = 0 }
    for entry in book.entries {
        sum = add(sum, entry)
    }
    return sum
}

/// A private declaration is not visible to packages that depend on this one.
function audit(book: Book) -> Bool effects { pure } {
    return length(book.entries) >= 0
}

/// The @entry of a dependency is not the program's entry point.
@entry
public function main() -> Int64 effects { pure } {
    return 99
}
