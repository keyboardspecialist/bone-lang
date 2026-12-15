module programs.stage1_rejected.refined_value_as_inout

type Small = refined Int64 where self < 10

function bump(x: inout Int64) -> () effects { pure } { x += 100 }

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    var small = Small(a)
    bump(inout small.value)
    return small.value
}
