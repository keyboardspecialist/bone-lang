module programs.quantifier_in_refinement

enum ListError {
    unsorted,
    has_negative(count: Int64),
}

type Sorted = refined List<Int64> where all i in 1 .. length(self) { self[i - 1] <= self[i] } fails ListError.unsorted
type Naturals = refined List<Int64> where all x in self { x >= 0 } fails ListError.has_negative(count x in self { x < 0 })
type Ranking = refined Map<Text, Int64> where all (_, place) in self { place >= 1 && place <= length(self) }

function median(values: Sorted) -> Int64
effects { pure }
requires { length(values.value) > 0 }
{
    return values.value[length(values.value) / 2]
}

function list_of(a: Int64, b: Int64, c: Int64) -> List<Int64> effects { pure } {
    return [a, b, c]
}

/// The value main prints.
public function launch(scenario: Int64, n: Int64) -> Int64 effects { pure } {
    let xs = list_of(1, n, 5)
    if scenario == 0 {
        // Without try a failed predicate is a defect.
        return median(Sorted(xs))
    }
    if scenario == 1 {
        let sorted = try Sorted(xs) recover {
            unsorted => Sorted([])
            has_negative(_) => Sorted([0])
        }
        return length(sorted.value)
    }
    if scenario == 2 {
        let naturals = try Naturals([n, -1, n]) recover {
            has_negative(count) => Naturals([count])
            unsorted => Naturals([])
        }
        return naturals.value[0]
    }
    if scenario == 3 {
        let ranking = Ranking(["ann": 1, "bob": n])
        return sum (_, place) in ranking.value { place }
    }
    let empty: List<Int64> = []
    return length(Sorted(empty).value) + length(Naturals(empty).value)
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, scenario: Int64, n: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(scenario, n)) + "\n")
    return 0
}
