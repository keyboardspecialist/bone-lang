module programs.index_rejected.element_field_as_inout

record Item { count: Int64 }

function bump(x: inout Int64) -> () effects { pure } { x += 1 }

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    var items = [Item { count = a }]
    bump(inout items[0].count)
    return items[0].count
}
