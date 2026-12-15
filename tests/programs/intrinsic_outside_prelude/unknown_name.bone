module programs.intrinsic_outside_prelude.unknown_name

@intrinsic("text.reverse")
function reverse(text: Text) -> Text
effects { pure }

@entry
public function launch(value: Int64) -> Int64 effects { pure } {
    return length(reverse("abc"))
}
