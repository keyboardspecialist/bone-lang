module programs.failure_unhandled_hosted

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

record Rejected {
    code: Int64,
    reason: Text,
}

enum UploadError {
    too_large(limit: Int64),
    offline,
}

function upload(console: borrow capability Console, size: Int64) -> Int64
effects { console.write<console>, fails<UploadError>, fails<Rejected> } {
    console.write("uploading\n")
    if size > 3 { fail UploadError.too_large(3) }
    if size == 3 { fail Rejected { code = 403, reason = "no \"write\" access" } }
    if size == 2 { fail UploadError.offline }
    console.write("uploaded\n")
    return size
}

@entry
public function launch(console: capability Console, arguments: List<Text>) -> Int64
effects {
    console.write<console>,
    fails<UploadError>, fails<Rejected>, fails<Text>
} {
    console.write("starting\n")
    let count = length(arguments)
    if count == 1 {
        if get(arguments, 0) == Option.some("fail") { fail "asked to fail" }
    }
    let uploaded = try upload(console, count)
    console.write("done\n")
    return uploaded + 10
}
