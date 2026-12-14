module programs.call_depth_limit_wide_frames

function wide(remaining: Int64, seed: Int64) -> Int64 effects { pure } decreases { remaining } {
    let v0 = seed + 1
    let v1 = v0 + 1
    let v2 = v1 + 1
    let v3 = v2 + 1
    let v4 = v3 + 1
    let v5 = v4 + 1
    let v6 = v5 + 1
    let v7 = v6 + 1
    let v8 = v7 + 1
    let v9 = v8 + 1
    let v10 = v9 + 1
    let v11 = v10 + 1
    let v12 = v11 + 1
    let v13 = v12 + 1
    let v14 = v13 + 1
    let v15 = v14 + 1
    if remaining == 0 {
        return v15
    } else {
        let below = wide(remaining - 1, seed)
        return below + v0 + v1 + v2 + v3 + v4 + v5 + v6 + v7 + v8 + v9 + v10 + v11
            + v12 + v13 + v14 + v15 - (v0 + v1 + v2 + v3 + v4 + v5 + v6 + v7 + v8 + v9
            + v10 + v11 + v12 + v13 + v14 + v15)
    }
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    return wide(a, b)
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, a: Int64, b: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(a, b)) + "\n")
    return 0
}
