module programs.index_rejected.nested_element_as_inout

function push(xs: inout List<Int64>) -> () effects { pure } { xs += [0] }

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    var grid = [[a], [2]]
    push(inout grid[1])
    return length(grid[1])
}
