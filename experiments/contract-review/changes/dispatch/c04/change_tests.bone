module dispatch.change_tests

use dispatch.time.Window
use dispatch.time.free_windows
use dispatch.time.larger
use dispatch.time.merge_windows
use dispatch.time.smaller
use dispatch.time.window

// merge_windows and free_windows as they were before the change.

function old_merge(windows: List<Window>) -> List<Window>
effects { pure }
{
    var sorted: List<Window> = []
    for w in windows {
        var placed: List<Window> = []
        var inserted = false
        for other in sorted {
            if !inserted && w.value.start < other.value.start {
                placed += [w]
                inserted = true
            }
            placed += [other]
        }
        if !inserted {
            placed += [w]
        }
        sorted = placed
    }
    var merged: List<Window> = []
    for w in sorted {
        let last = length(merged) - 1
        if last >= 0 && w.value.start <= merged[last].value.end {
            let end = larger(merged[last].value.end, w.value.end)
            merged[last] = window(merged[last].value.start, end)
        } else {
            merged += [w]
        }
    }
    return merged
}

function old_free(outer: Window, busy: List<Window>) -> List<Window>
effects { pure }
{
    var free: List<Window> = []
    var cursor = outer.value.start
    for taken in old_merge(busy) {
        let start = larger(taken.value.start, outer.value.start)
        if start > cursor && cursor < outer.value.end {
            free += [window(cursor, smaller(start, outer.value.end))]
        }
        cursor = larger(cursor, taken.value.end)
    }
    if cursor < outer.value.end {
        free += [window(cursor, outer.value.end)]
    }
    return free
}

function next_seed(seed: Int64) -> Int64
effects { pure }
requires { seed >= 0 && seed < 1000003 }
ensures { result >= 0 && result < 1000003 }
{
    return (seed * 7919 + 13) % 1000003
}

function sample(seed: Int64, count: Int64) -> List<Window>
effects { pure }
requires { seed >= 0 && seed < 1000003 && count >= 0 && count <= 20 }
{
    var windows: List<Window> = []
    var state = seed
    for i in 0 .. count {
        state = next_seed(state)
        let start = 400 + (state % 30) * 20
        state = next_seed(state)
        let span = 10 + (state % 8) * 20
        windows += [window(start, smaller(start + span, 1440))]
    }
    return windows
}

test "busy time after the outer window leaves the end free" {
    let outer = window(480, 600)
    free_windows(outer, [window(700, 800)]) == [outer] && free_windows(outer, [window(550, 560), window(650, 700)]) == [window(480, 550), window(560, 600)] && free_windows(outer, [window(600, 620)]) == [outer]
}

test "busy time before and around the outer window" {
    let outer = window(480, 600)
    let nothing: List<Window> = []
    free_windows(outer, [window(300, 400)]) == [outer] && free_windows(outer, [window(400, 500)]) == [window(500, 600)] && free_windows(outer, [window(300, 900)]) == nothing
}

test "merging and free time agree with the old functions" {
    var same = true
    var seed = 7
    for round in 0 .. 80 {
        seed = next_seed(seed)
        let busy = sample(seed, round % 8)
        let outer = window(450 + (round % 5) * 40, 650 + (round % 7) * 60)
        same = same && merge_windows(busy) == old_merge(busy) && free_windows(outer, busy) == old_free(outer, busy)
    }
    same
}
