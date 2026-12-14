module programs.list_deep_nesting

// Lists of lists of lists, empty inner lists, indexes that are blocks and
// calls, and a deeply nested literal.

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

function cube_total(cube: List<List<List<Int64>>>) -> Int64 effects { pure } {
    var sum = 0
    for layer in cube {
        for line in layer {
            for x in line { sum += x }
        }
    }
    return sum
}

function middle(xs: List<Int64>) -> Int64 effects { pure } { return length(xs) / 2 }

@entry
public function launch(console: capability Console) -> ()
effects { console.write<console> }
{
    var cube = [[[1, 2], [3]], [[4], [], [5, 6, 7]]]
    cube[1][2][1] += 100
    cube[0][1] += [8]
    cube[1][1] = [9]
    cube += [[]]
    cube[2] += [[]]
    cube[2][0] += [10]
    console.write("total " + to_text(cube_total(cube)) + " layers " + to_text(length(cube)) + "\n")
    // Index expressions that are blocks, calls and other elements.
    let picked = cube[{
        let k = 1
        k
    }][middle(cube[1][2]) + 1][{ 0 }]
    let chained = cube[cube[0][0][0]][cube[0][0][0] + 1][cube[0][0][0] - 1]
    console.write("picked " + to_text(picked) + " chained " + to_text(chained) + "\n")
    // Empty lists at every level.
    let empties: List<List<List<Int64>>> = [[], [[]], [[], []]]
    console.write("empties " + to_text(length(empties)) + to_text(length(empties[0])) + to_text(length(empties[1])) + to_text(length(empties[1][0])) + to_text(length(empties[2])) + " total " + to_text(cube_total(empties)) + "\n")
    if empties[1][0] == [] && empties[1] == [[]] && empties[0] != empties[1] {
        console.write("empty comparisons\n")
    }
    // Six levels in one literal.
    var deep = [[[[[[42]]]]]]
    deep[0][0][0][0][0][0] += 1
    deep[0][0][0][0][0] += [7]
    console.write("deep " + to_text(deep[0][0][0][0][0][0]) + " " + to_text(deep[0][0][0][0][0][1]) + "\n")
    // A long literal.
    let long = [1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 9223372036854775807, -9223372036854775807 - 1]
    console.write("long " + to_text(length(long)) + " " + to_text(long[40]) + " " + to_text(long[41]) + "\n")
    // A literal written over several lines with a trailing comma.
    let rows = [
        [1, 2],
        [3, 4],
    ]
    console.write("rows " + to_text(rows[1][0]) + "\n")
}
