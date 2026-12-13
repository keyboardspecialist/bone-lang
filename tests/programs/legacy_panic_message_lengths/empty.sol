module programs.legacy_panic_message_lengths.empty

@entry
public function launch() -> Int64 effects { panic } {
    panic ""
}
