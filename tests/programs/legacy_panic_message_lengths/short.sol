module programs.legacy_panic_message_lengths.short

@entry
public function launch() -> Int64 effects { panic } {
    panic "represented terminal panic"
}
