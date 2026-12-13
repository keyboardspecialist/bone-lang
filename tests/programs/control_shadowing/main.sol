module programs.control_shadowing

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let a = a + 1
    let result = {
        let a = a * 10
        let b = a + b
        b
    }
    return result + a + b
}
