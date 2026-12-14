module programs.legacy_depth_limit_inside_old_snapshot

function forever(value: Int64) -> Int64 effects { diverge } { return forever(0) }

function checked(value: Int64) -> Int64 effects { diverge }
ensures { result == old(value) } { return forever(value) }

@entry
public function launch() -> Int64 effects { diverge } { return checked(42) }
