module programs.modify_statement

record Settings {
    volume: Int64,
    muted: Bool,
}

function louder(settings: inout Settings) -> () effects { pure } {
    settings.volume += 1
}

function adjusted(settings: Settings, amount: Int64) -> Settings effects { pure }
ensures { result.volume == settings.volume + amount }
{
    modify settings {
        settings.volume += amount
        louder(settings)
        settings.volume -= 1
    }
    return settings
}

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let settings = Settings { volume = a, muted = false }
    let changed = adjusted(settings, b)
    modify changed {
        changed.muted = true
    }
    if changed.muted && !settings.muted { return changed.volume * 100 + settings.volume }
    return 0
}
