module run.configuration

@entry
public function launch(configuration: capability Configuration) -> Int64
effects { configuration.read<configuration> } {
    if configuration.read("mode") == Option.some("test") {
        return 7
    } else {
        return 1
    }
}
