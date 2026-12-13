module programs.legacy_entry_custom_capabilities_bound

capability Source {
    function read() -> Int64 effects { pure } { return 1 }
}

capability Provider {
    function read() -> Int64 effects { pure } { return 2 }
}

@entry
public function launch(left: capability Source, right: capability Source,
    provider: capability Provider) -> Int64 effects { pure } {
    let kept_left = left
    let kept_right = right
    let kept_provider = provider
    return 17
}
