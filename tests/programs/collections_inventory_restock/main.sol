module programs.collections_inventory_restock

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Arguments {
    function count() -> Int64 effects { process.arguments.count<Self> }
    function get(index: Int64) -> Option<Text> effects { process.arguments.get<Self> }
}

record Rule { minimum: Int64, batch: Int64 }

function sold(stock: inout Map<Text, Int64>, item: Text, quantity: Int64) -> ()
effects { pure }
requires {
    quantity > 0
    get(stock, item) != Option.none
    stock[item] >= quantity
}
ensures {
    stock[item] == old(stock)[item] - quantity
    all (other, n) in old(stock) { other == item || stock[other] == n }
}
{
    stock[item] -= quantity
}

// Brings every item below its minimum back up, in whole batches.
function restocked(stock: Map<Text, Int64>, rules: Map<Text, Rule>) -> Map<Text, Int64>
effects { pure }
requires { all (item, _) in stock { get(rules, item) != Option.none } }
ensures {
    keys(result) == keys(stock)
    all (item, n) in result { n >= rules[item].minimum }
    all (item, n) in result { n >= stock[item] && (n - stock[item]) % rules[item].batch == 0 }
}
{
    var out = stock
    for (item, n) in stock {
        let rule = rules[item]
        while out[item] < rule.minimum decreases { rule.minimum - out[item] } {
            out[item] += rule.batch
        }
    }
    return out
}

function report(stock: Map<Text, Int64>) -> Text effects { pure } {
    var out = ""
    for (item, n) in stock { out += item + "=" + to_text(n) + " " }
    return out + "(total " + to_text(sum (_, n) in stock { n }) + ")"
}

@entry
public function launch(console: capability Console, arguments: capability Arguments) -> ()
effects { console.write<console> process.arguments.count<arguments> process.arguments.get<arguments> }
{
    var stock = ["tea": 10, "rice": 4, "salt": 1]
    let rules = ["tea": Rule { minimum = 5, batch = 6 }, "rice": Rule { minimum = 3, batch = 2 }, "salt": Rule { minimum = 1, batch = 10 }]
    console.write("start: " + report(stock) + "\n")
    // Arguments come in pairs: item, quantity.
    let total = arguments.count()
    var i = 0
    while i + 1 < total decreases { total - i } {
        let item = match arguments.get(i) {
            some(text) => text
            none => ""
        }
        let quantity = match arguments.get(i + 1) {
            some(text) => match to_int(text) {
                some(n) => n
                none => 0
            }
            none => 0
        }
        sold(stock, item, quantity)
        console.write("sold " + to_text(quantity) + " " + item + ": " + report(stock) + "\n")
        stock = restocked(stock, rules)
        console.write("restocked: " + report(stock) + "\n")
        i += 2
    }
}
