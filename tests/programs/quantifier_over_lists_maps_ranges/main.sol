module programs.quantifier_over_lists_maps_ranges

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

record Line { item: Text, quantity: Int64, price: Int64 }

function yes(b: Bool) -> Text effects { pure } {
    if b { return "true" }
    return "false"
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    let xs = [3, 1, 4, 1, 5, 9, 2, 6]
    console.write("list: all>0 " + yes(all x in xs { x > 0 }) + ", all<9 " + yes(all x in xs { x < 9 })
        + ", any==9 " + yes(any x in xs { x == 9 }) + ", any==7 " + yes(any x in xs { x == 7 })
        + ", count odd " + to_text(count x in xs { x % 2 == 1 }) + ", sum " + to_text(sum x in xs { x })
        + ", sum of squares " + to_text(sum x in xs { x * x }) + "\n")
    let lines = [Line { item = "pen", quantity = 3, price = 2 }, Line { item = "pad", quantity = 1, price = 5 }]
    console.write("records: total " + to_text(sum line in lines { line.quantity * line.price })
        + ", any pad " + yes(any line in lines { line.item == "pad" }) + "\n")
    let stock = ["apple": 3, "pear": 0, "plum": 7]
    console.write("map: all>=0 " + yes(all (name, n) in stock { n >= 0 }) + ", any empty " + yes(any (_, n) in stock { n == 0 })
        + ", count long names " + to_text(count (name, _) in stock { length(name) > 4 })
        + ", sum " + to_text(sum (_, n) in stock { n })
        + ", sum of name lengths " + to_text(sum (name, _) in stock { length(name) })
        + ", key and value " + to_text(sum (name, n) in stock { length(name) * n }) + "\n")
    console.write("range: sum 0..10 " + to_text(sum i in 0 .. 10 { i }) + ", count even 0..10 " + to_text(count i in 0 .. 10 { i % 2 == 0 })
        + ", all in range " + yes(all i in 0 .. length(xs) { xs[i] >= 1 })
        + ", any adjacent equal " + yes(any i in 1 .. length(xs) { xs[i - 1] == xs[i] })
        + ", negative bounds " + to_text(sum i in -3 .. 2 { i })
        + ", ignored name " + to_text(sum _ in 0 .. 4 { 10 }) + "\n")
    let words = ["a", "bb", "", "ccc"]
    console.write("text list: " + to_text(count w in words { w == "" }) + " " + to_text(sum w in words { length(w) }) + "\n")
    let grid = [[1, 2], [3, 4], [5]]
    console.write("lists of lists: " + to_text(sum row in grid { sum x in row { x } }) + " " + yes(all row in grid { length(row) > 0 }) + "\n")
}
