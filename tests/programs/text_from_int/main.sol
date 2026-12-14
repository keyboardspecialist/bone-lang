module programs.text_from_int

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

function line(console: borrow capability Console, value: Int64) -> ()
effects { console.write<console> }
{
    console.write(to_text(value) + "\n")
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    line(console, 0)
    line(console, 7)
    line(console, -7)
    line(console, 10)
    line(console, -10)
    line(console, 1000000)
    line(console, 9223372036854775807)
    line(console, -9223372036854775807)
    line(console, -9223372036854775808)
    line(console, -9223372036854775807 - 1)
    // The result is ordinary text.
    let big = to_text(9223372036854775807)
    console.write(to_text(length(big)) + " " + to_text(length(to_text(-9223372036854775808))) + "\n")
    if to_text(-0) == "0" && to_text(0 - 0) == to_text(0) { console.write("no negative zero\n") }
    console.write(to_text(12) + to_text(34) + "\n")
}
