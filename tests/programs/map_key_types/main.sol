module programs.map_key_types

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

record Point { x: Int64, y: Int64 }

enum Suit {
    hearts,
    spades,
    other(name: Text),
}

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    var by_point: Map<Point, Text> = [Point { x = 1, y = 2 }: "a"]
    by_point[Point { x = 2, y = 1 }] = "b"
    by_point[Point { y = 2, x = 1 }] = "A"
    console.write(by_point[Point { x = 1, y = 2 }] + by_point[Point { x = 2, y = 1 }] + to_text(length(by_point)) + "\n")
    var by_tuple = [(1, "one"): 1, (1, "uno"): 2]
    by_tuple[(1, "one")] += 10
    console.write(to_text(by_tuple[(1, "one")]) + " " + to_text(by_tuple[(1, "uno")]) + "\n")
    var by_suit = [Suit.hearts: 1, Suit.other("stars"): 2]
    by_suit[Suit.spades] = 3
    by_suit[Suit.other("moons")] = 4
    by_suit[Suit.other("stars")] += 20
    console.write(to_text(by_suit[Suit.other("stars")]) + " " + to_text(by_suit[Suit.other("moons")]) + " " + to_text(length(by_suit)) + "\n")
    let by_bool = [true: "yes", false: "no"]
    console.write(by_bool[1 < 2] + by_bool[1 > 2] + "\n")
    var by_int = [-1: "minus one", 0: "zero", 9223372036854775807: "largest"]
    by_int[-9223372036854775807 - 1] = "least"
    console.write(by_int[0 - 1] + ", " + by_int[9223372036854775807] + ", " + by_int[-9223372036854775807 - 1] + "\n")
    var by_text = ["": 0, "a": 1, "é": 2, "e": 3]
    by_text["é"] += 10
    console.write(to_text(by_text["é"]) + " " + to_text(by_text["e"]) + " " + to_text(by_text[""]) + "\n")
    var by_list: Map<List<Int64>, Text> = [[1, 2]: "one two", []: "nothing"]
    by_list[[2, 1]] = "two one"
    var key = [1]
    key += [2]
    console.write(by_list[key] + ", " + by_list[[]] + ", " + by_list[[2, 1]] + "\n")
    var by_map: Map<Map<Text, Int64>, Int64> = [["a": 1, "b": 2]: 1]
    by_map[["b": 2, "a": 1]] += 1
    by_map[["a": 1]] = 5
    console.write(to_text(by_map[["a": 1, "b": 2]]) + " " + to_text(length(by_map)) + "\n")
    var by_option = [Option.some(1): "some", Option.none: "none"]
    console.write(by_option[Option.none] + by_option[Option.some(1)] + "\n")
    var nested_key = [(Point { x = 0, y = 0 }, [Suit.hearts]): 1]
    nested_key[(Point { x = 0, y = 0 }, [Suit.hearts])] += 1
    console.write(to_text(nested_key[(Point { x = 0, y = 0 }, [Suit.hearts])]) + "\n")
}
