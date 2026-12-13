module programs.legacy_branch_divide_input

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    if n < 0 { return 7 } else { return 84 / n }
}
