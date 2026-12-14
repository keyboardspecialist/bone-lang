module programs.quantifier_empty_sources

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

function yes(b: Bool) -> Text effects { pure } {
    if b { return "true" }
    return "false"
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    let none: List<Int64> = []
    let nothing: Map<Text, Int64> = [:]
    // The bodies would be defects if they ran.
    console.write("list:  all " + yes(all x in none { 1 / 0 == x }) + ", any " + yes(any x in none { 1 / 0 == x })
        + ", count " + to_text(count x in none { 1 / 0 == x }) + ", sum " + to_text(sum x in none { 1 / 0 }) + "\n")
    console.write("map:   all " + yes(all (k, v) in nothing { 1 / 0 == v }) + ", any " + yes(any (k, v) in nothing { 1 / 0 == v })
        + ", count " + to_text(count (k, v) in nothing { 1 / 0 == v }) + ", sum " + to_text(sum (k, v) in nothing { 1 / 0 }) + "\n")
    console.write("range: all " + yes(all i in 0 .. 0 { 1 / 0 == i }) + ", any " + yes(any i in 5 .. 2 { 1 / 0 == i })
        + ", count " + to_text(count i in 0 .. -1 { 1 / 0 == i }) + ", sum " + to_text(sum i in 9223372036854775807 .. -9223372036854775807 { 1 / 0 }) + "\n")
    let empty_literal: List<Text> = []
    console.write("literal: " + yes(all w in empty_literal { false }) + " " + to_text(sum (_, v) in remove(["k": 1], "k") { v }) + "\n")
}
