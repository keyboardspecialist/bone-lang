module programs.list_rejected.capability_element

@entry
public function launch(console: capability Console) -> () effects { console.write<console> } {
    let consoles = [console]
}
