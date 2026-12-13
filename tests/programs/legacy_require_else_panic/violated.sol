module programs.legacy_require_else_panic.violated

@entry
public function launch() -> Int64 effects { panic } {
    require false else { panic "require fallback" }
    return 42
}
