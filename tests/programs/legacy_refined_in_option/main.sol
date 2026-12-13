module programs.legacy_refined_in_option

type Positive = refined Int64 where self > 0

function wrapped(value: Int64) -> Option<Positive> effects { pure } {
    return Option.some(Positive(value))
}

@entry
public function launch() -> Int64 effects { pure } {
    let ignored = wrapped(1)
    return 42
}
