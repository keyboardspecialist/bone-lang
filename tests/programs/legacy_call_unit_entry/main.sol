module programs.legacy_call_unit_entry

function helper() -> () effects { pure } {
    return ()
}

@entry
public function launch() -> () effects { pure } {
    return helper()
}
