module example.scalar_echo

@entry
public function launch(value: Int64) -> Int64 effects { pure } {
    return value
}
