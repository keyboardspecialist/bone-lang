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

/// An ordered sequence of values of one type: `[a, b, c]`, `list[index]`,
/// `list + other`, `for element in list { ... }`.
@intrinsic("list")
public type List<T>

/// The number of elements in list.
@stable("sol.prelude.length.list")
@intrinsic("list.length")
public function length<T>(list: List<T>) -> Int64
effects { pure }

/// The element at index, or none when index is not a position in list.
@stable("sol.prelude.get.list")
public function get<T>(list: List<T>, index: Int64) -> Option<T>
effects { pure }
{
    if index >= 0 && index < length(list) {
        return Option.some(list[index])
    }
    return Option.none
}
