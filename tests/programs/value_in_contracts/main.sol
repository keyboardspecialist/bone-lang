module programs.value_in_contracts

type Percent = refined Int64 where self >= 0 && self <= 100
// A refinement of a refinement reads the inner value with .value.
type SmallPercent = refined Percent where self.value <= 10
type Name = refined Text where length(self) > 0
type Tagged<T> = distinct T

record Discount {
    rate: Percent,
    label: Name,
}

function apply(price: Int64, discount: Discount) -> Int64 effects { pure }
requires {
    price >= 0
    discount.rate.value < 100 || price == 0
}
ensures {
    result <= price
    result == price - price * discount.rate.value / 100
}
{
    return price - price * discount.rate.value / 100
}

// The ensures clause is wrong for odd values: it claims the result is even.
function halve(value: Tagged<Int64>) -> Tagged<Int64> effects { pure }
ensures { result.value * 2 == value.value }
{
    return Tagged<Int64>(value.value / 2)
}

/// The value main prints.
public function launch(selector: Int64, input: Int64) -> Int64 effects { pure } {
    if selector == 0 {
        let discount = Discount { rate = Percent(input), label = Name("sale") }
        return apply(1000, discount)
    }
    if selector == 1 { return SmallPercent(Percent(input)).value.value * 3 }
    return halve(Tagged<Int64>(input)).value
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, selector: Int64, input: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(selector, input)) + "\n")
    return 0
}
