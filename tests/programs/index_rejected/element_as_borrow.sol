module programs.index_rejected.element_as_borrow

function size(xs: borrow List<Int64>) -> Int64 effects { pure } { return length(xs) }

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    var grid = [[a], [2]]
    return size(grid[0])
}
