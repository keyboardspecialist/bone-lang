module programs.stage1_rejected.field_of_a_type_name

record Point { x: Int64, y: Int64 }

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    return Point.x + a
}
