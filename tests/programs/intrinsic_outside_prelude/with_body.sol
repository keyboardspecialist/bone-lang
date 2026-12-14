module programs.intrinsic_outside_prelude.with_body

@intrinsic("int.to_text")
function format(value: Int64) -> Text effects { pure } {
    return "0"
}

@entry
public function launch(value: Int64) -> Int64 effects { pure } {
    return length(format(value))
}
