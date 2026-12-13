module programs.legacy_require_else_unreachable

@entry
public function launch() -> Int64 effects { pure } {
    require false else { unreachable }
    return 42
}
