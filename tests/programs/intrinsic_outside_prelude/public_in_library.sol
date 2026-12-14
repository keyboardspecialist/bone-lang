module programs.intrinsic_outside_prelude.public_in_library

@intrinsic("text.to_int")
public function parse(text: Text) -> Option<Int64>
effects { pure }

@entry
public function launch(value: Int64) -> Int64 effects { pure } {
    return value
}
