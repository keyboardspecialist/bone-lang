module programs.inout_record

record Stats {
    count: Int64,
    total: Int64,
}

function record_sample(stats: inout Stats, sample: Int64) -> () effects { pure } {
    stats.count += 1
    stats.total += sample
}

function reset(stats: inout Stats) -> Stats effects { pure } {
    let previous = stats
    stats = Stats { count = 0, total = 0 }
    return previous
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    var stats = Stats { count = 0, total = 0 }
    record_sample(inout stats, a)
    record_sample(inout stats, b)
    let previous = reset(inout stats)
    record_sample(inout stats, 1)
    return previous.count * 100000 + previous.total * 100 + stats.count * 10 + stats.total
}

@entry
public function main(console: capability Console, a: Int64, b: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(a, b)) + "\n")
    return 0
}
