module example.plain_branch

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    if n < 0 { return 7 } else { return 84 / n }
}
