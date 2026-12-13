module programs.failure_partial_recovery_missing_variant

enum NetworkError {
    timeout,
    refused(status: Int64),
}

enum DiskError {
    full,
}

function load(source: Int64) -> Int64 effects { fails<NetworkError>, fails<DiskError> } {
    if source == 1 { fail NetworkError.timeout }
    if source == 2 { fail DiskError.full }
    return source
}

@entry
public function launch(source: Int64) -> Int64 effects { fails<DiskError> } {
    return try load(source) recover {
        timeout => 0
        refused(status) if status >= 500 => 0 - 2
    }
}
