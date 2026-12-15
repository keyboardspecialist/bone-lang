module programs.intrinsic_outside_prelude.known_name

// A program cannot bind its own declaration to an intrinsic, even an existing one.
@intrinsic("text.length")
function count(text: Text) -> Int64
effects { pure }

@entry
public function launch(value: Int64) -> Int64 effects { pure } {
    return count("abc")
}
