module programs.prelude_local_names_shadow.shadow_only_inside_block

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    let xs = [n, n, n]
    var total = 0
    if n > 0 {
        let length = 100
        total += length
    }
    return total + length(xs)
}
