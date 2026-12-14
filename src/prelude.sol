module sol.prelude

public enum Option<T> {
    none,
    some(value: T),
}

/// Standard output, supplied by the host to an entry point that takes it.
public capability Console {
    /// Writes value to standard output, with no added newline.
    function write(value: Text) -> () effects { console.write<Self> }
}

/// The host's configuration values, given with `--config=KEY=VALUE`.
public capability Configuration {
    /// The value given for key, or none.
    function read(key: Text) -> Option<Text> effects { configuration.read<Self> }
}

/// The number of characters in text.
@stable("sol.prelude.length.text")
@intrinsic("text.length")
public function length(text: Text) -> Int64
effects { pure }
ensures { result >= 0 }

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
ensures { result >= 0 }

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

/// Associations from keys to values, each key at most once, in the order
/// the keys were first inserted: `[key: value]`, `map[key]`,
/// `for (key, value) in map { ... }`. Keys are compared with `==`.
@intrinsic("map")
public type Map<K, V>

/// The number of entries in map.
@stable("sol.prelude.length.map")
@intrinsic("map.length")
public function length<K, V>(map: Map<K, V>) -> Int64
effects { pure }
ensures { result >= 0 }

/// The value map holds for key, or none when it holds none.
@stable("sol.prelude.get.map")
@intrinsic("map.get")
public function get<K, V>(map: Map<K, V>, key: K) -> Option<V>
effects { pure }

/// map without the entry for key; the other entries keep their order.
@intrinsic("map.remove")
public function remove<K, V>(map: Map<K, V>, key: K) -> Map<K, V>
effects { pure }
ensures { length(result) <= length(map) }

/// The keys of map, in insertion order.
public function keys<K, V>(map: Map<K, V>) -> List<K>
effects { pure }
ensures { length(result) == length(map) }
{
    var found: List<K> = []
    for (key, _) in map {
        found += [key]
    }
    return found
}
