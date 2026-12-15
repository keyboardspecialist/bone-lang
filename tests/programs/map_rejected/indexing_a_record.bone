module programs.map_rejected.indexing_a_record

record Pair { a: Int64, b: Int64 }

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    let p = Pair { a = 1, b = 2 }
    return p["a"]
}
