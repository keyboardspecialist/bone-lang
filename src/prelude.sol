module sol.prelude

public enum Option<T> {
    none,
    some(value: T),
}
