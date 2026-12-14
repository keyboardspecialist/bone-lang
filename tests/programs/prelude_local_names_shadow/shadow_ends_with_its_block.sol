module programs.prelude_local_names_shadow.shadow_ends_with_its_block

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    let xs = [n, n, n]
    if n > 0 {
        let length = 100
        return length(xs) + length
    }
    return length(xs)
}
