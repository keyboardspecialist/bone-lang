module programs.legacy_call_mutual_recursion_depth_limit

function left() -> Int64 effects { pure } { return right() }
function right() -> Int64 effects { pure } { return left() }

@entry
public function launch() -> Int64 effects { pure } { return left() }
