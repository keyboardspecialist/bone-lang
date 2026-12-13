module programs.legacy_requires_text_equality

@entry
public function launch() -> Int64 effects { pure } requires { "represented" == "represented" } {
    return 42
}
