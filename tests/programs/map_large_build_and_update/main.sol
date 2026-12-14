module programs.map_large_build_and_update

/// Builds and updates maps of a few thousand entries. Finding a key looks at
/// the entries in turn, so each step costs time in proportion to the size of
/// the map; what must not happen is the whole map being copied at each step,
/// which a map of this size would not survive.

record Tally {
    hits: Int64,
    samples: List<Int64>,
}

/// Inserts `count` integer keys, then updates every value where it is.
function integers(count: Int64) -> Int64
effects { pure }
{
    var counts: Map<Int64, Int64> = [:]
    for index in 0 .. count {
        counts[index * 7] = index % 10
    }
    for index in 0 .. count {
        counts[index * 7] += 1
    }
    return sum (key, value) in counts { key % 3 + value } % 1000003
}

/// Text keys, with a record holding a list as the value: an update reaches
/// through the map into the record and the list.
function texts(count: Int64) -> Int64
effects { pure }
{
    var tallies: Map<Text, Tally> = [:]
    for index in 0 .. count {
        tallies["key" + to_text(index)] = Tally { hits = 0, samples = [] }
    }
    for round in 0 .. 4 {
        for index in 0 .. count {
            let key = "key" + to_text(index)
            tallies[key].hits += round
            tallies[key].samples += [index + round]
        }
    }
    var total = 0
    for (key, tally) in tallies {
        total = (total + tally.hits * length(key) + sum sample in tally.samples { sample })
            % 1000003
    }
    return total
}

/// Removing gives a new map each time; a copy taken first keeps every entry.
function removals(count: Int64) -> Int64
effects { pure }
{
    var entries: Map<Int64, Int64> = [:]
    for index in 0 .. count {
        entries[index] = index * index
    }
    let before = entries
    for index in 0 .. count / 2 {
        entries = remove(entries, index * 2)
    }
    entries[1] = -1
    return (length(before) * 3 + length(entries) + before[1] + entries[1]
        + sum key in keys(entries) { key }) % 1000003
}

/// The value main prints.
public function launch(count: Int64) -> Int64
effects { pure }
{
    return (integers(count) + 3 * texts(count / 4) + 5 * removals(count / 8)) % 1000003
}

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

@entry
public function main(console: capability Console, count: Int64) -> Int64
effects { console.write<console> } {
    console.write(to_text(launch(count)) + "\n")
    return 0
}
