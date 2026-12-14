module programs.entry_calls_itself

@entry
public function launch(n: Int64) -> Int64 effects { pure } decreases { n } {
    if n == 0 { return 1 } else { return launch(n - 1) + launch(n - 1) }
}
