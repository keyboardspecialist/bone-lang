module programs.for_return_fail_try

// return and fail leave a for loop from anywhere in its body; try ... recover
// handles a failure inside the body and the loop goes on.

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Configuration {
    function read(key: Text) -> Option<Text> effects { configuration.read<Self> }
}

enum ParseError {
    not_a_number(position: Int64),
}

// The position of the first element equal to wanted, or -1.
function position(xs: List<Text>, wanted: Text) -> Int64 effects { pure } {
    for i in 0 .. length(xs) {
        if xs[i] == wanted { return i }
    }
    return -1
}

function parse(word: Text, position: Int64) -> Int64 effects { fails<ParseError> } {
    return match to_int(word) {
        some(value) => value
        none => { fail ParseError.not_a_number(position) }
    }
}

// Fails at the first element that is not a number.
function sum_all(words: List<Text>) -> Int64 effects { fails<ParseError> } {
    var total = 0
    for i in 0 .. length(words) {
        total += try parse(words[i], i)
    }
    return total
}

// Skips the elements that are not numbers.
function sum_valid(words: List<Text>) -> Int64 effects { pure } {
    var total = 0
    for i in 0 .. length(words) {
        total += try parse(words[i], i) recover {
            not_a_number(at) => 0
        }
    }
    return total
}

@entry
public function launch(console: capability Console, configuration: capability Configuration) -> Int64
effects { console.write<console>, configuration.read<configuration> }
{
    var words: List<Text> = []
    for key in ["a", "b", "c", "d"] {
        match configuration.read(key) {
            some(text) => { words += [text] }
            none => { break }
        }
    }
    console.write("read " + to_text(length(words)) + " words\n")
    console.write("position of x: " + to_text(position(words, "x")) + "\n")
    console.write("valid sum: " + to_text(sum_valid(words)) + "\n")
    let total = try sum_all(words) recover {
        not_a_number(at) => {
            console.write("not a number at " + to_text(at) + "\n")
            return 1
        }
    }
    console.write("sum: " + to_text(total) + "\n")
    // A defect inside the body (at a "0") stops the program after the earlier output.
    for word in words {
        if word == "0" { console.write(words[length(words)]) }
        console.write(word + " ")
    }
    console.write("\n")
    return 0
}
