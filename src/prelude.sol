module sol.prelude

public enum Option<T> {
    none,
    some(value: T),
}

/// The number of characters in text.
@stable("sol.prelude.length.text")
@intrinsic("text.length")
public function length(text: Text) -> Int64
effects { pure }

/// value in decimal, with a leading `-` when it is negative.
@intrinsic("int.to_text")
public function to_text(value: Int64) -> Text
effects { pure }

/// The integer text spells: an optional `-` and decimal digits, nothing else.
/// none for any other text and for a value outside Int64.
@intrinsic("text.to_int")
public function to_int(text: Text) -> Option<Int64>
effects { pure }
