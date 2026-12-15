module programs.stage1_rejected.value_as_inout

type UserId = distinct Int64

function bump(x: inout Int64) -> () effects { pure } { x += 1 }

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    var id = UserId(a)
    bump(inout id.value)
    return id.value
}
