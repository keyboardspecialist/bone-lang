module programs.legacy_entry_result_type_rejected

enum Failure { failed }

@entry
public function launch() -> Result<Int64, Failure> effects { pure }
ensures { success => result > 0 }
{
    return ok(42)
}
