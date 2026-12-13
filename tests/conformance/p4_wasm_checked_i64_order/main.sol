module conformance.p4_wasm_checked_i64_order

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return (a + 1) / b
}
