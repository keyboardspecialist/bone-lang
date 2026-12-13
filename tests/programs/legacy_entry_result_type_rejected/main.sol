module programs.legacy_entry_result_type_rejected

enum Failure { failed }

enum Outcome<T, E> { ok(value: T), err(error: E) }

@entry
public function launch() -> Outcome<Int64, Failure> effects { pure }
ensures { result == Outcome.ok(42) }
{
    return Outcome.ok(42)
}
