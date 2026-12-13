module programs.legacy_ensures_unit_entry

@entry
public function launch() -> () effects { pure } ensures { true } {
    return ()
}
