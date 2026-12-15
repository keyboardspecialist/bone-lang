module tested.ledger

public record Entry {
    net: Int64,
    tax: Int64,
    total: Int64,
}

/// An entry whose total was worked out from its parts. No input put together
/// at random is one; the tests build some.
public type Posted = refined Entry where self.net > 50 && self.tax >= 0 && self.total == self.net * 7 + self.tax * 13

/// Takes an entry worked out elsewhere, with its total.
public function post(net: Int64, tax: Int64, total: Int64) -> Posted
effects { pure }
requires { net > 50 && tax >= 0 && total == net * 7 + tax * 13 }
{
    return Posted(Entry { net = net, tax = tax, total = total })
}

/// What the entry is worth without its tax.
public function before_tax(entry: Posted) -> Int64
effects { pure }
ensures { result > 0 }
{
    return entry.value.total - entry.value.tax * 13
}

/// The tax as a share of the total, in percent.
public function tax_share(entry: Posted) -> Int64
effects { pure }
ensures { result >= 0 && result <= 100 }
{
    return entry.value.tax * 13 * 100 / entry.value.total
}

test "an entry is worth its net part before tax" before_tax(post(60, 4, 472)) == 420 && before_tax(post(100, 0, 700)) == 700

test "an entry without tax has no tax share" tax_share(post(100, 0, 700)) == 0 && tax_share(post(70, 0, 490)) == 0
