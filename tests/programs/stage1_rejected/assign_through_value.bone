module programs.stage1_rejected.assign_through_value

type UserId = distinct Int64
type Small = refined Int64 where self < 10

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    var id = UserId(a)
    id.value += 1
    var small = Small(a)
    small.value = 50
    var smalls = [Small(1)]
    smalls[0].value = 70
    return id.value + small.value + smalls[0].value
}
