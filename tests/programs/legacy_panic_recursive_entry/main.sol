module programs.legacy_panic_recursive_entry

@entry
public function launch(n: Int64) -> Int64 effects { panic } {
    if n <= 0 { panic "bottom" } else { return launch(n - 1) }
}
