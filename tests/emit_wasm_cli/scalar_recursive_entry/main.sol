module conformance.scalar_recursive_entry

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    if n == 0 { return 1 } else { return launch(n - 1) + launch(n - 1) }
}
