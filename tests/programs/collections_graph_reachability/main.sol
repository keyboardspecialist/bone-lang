module programs.collections_graph_reachability

capability Console {
    function write(value: Text) -> () effects { console.write<Self> }
}

capability Arguments {
    function count() -> Int64 effects { process.arguments.count<Self> }
    function get(index: Int64) -> Option<Text> effects { process.arguments.get<Self> }
}

// Every edge leads to a node of the graph.
function closed(graph: Map<Text, List<Text>>) -> Bool effects { pure } {
    return all (_, targets) in graph { all t in targets { get(graph, t) != Option.none } }
}

// The nodes reachable from start, in the order a worklist search finds them.
function reachable(graph: Map<Text, List<Text>>, start: Text) -> List<Text>
effects { pure }
requires {
    closed(graph)
    get(graph, start) != Option.none
}
ensures {
    length(result) > 0 && result[0] == start
    all i in 0 .. length(result) { all j in i + 1 .. length(result) { result[i] != result[j] } }
    all node in result { all t in graph[node] { any r in result { r == t } } }
}
{
    var seen: Map<Text, Bool> = [start: true]
    var order = [start]
    var work = [start]
    // Each node enters the worklist at most once, so the loop ends.
    while length(work) > 0 decreases { length(graph) * 2 - length(order) + length(work) } {
        let node = work[length(work) - 1]
        var rest: List<Text> = []
        for i in 0 .. length(work) - 1 { rest += [work[i]] }
        work = rest
        for t in graph[node] {
            if get(seen, t) == Option.none {
                seen[t] = true
                order += [t]
                work += [t]
            }
        }
    }
    return order
}

function show(nodes: List<Text>) -> Text effects { pure } {
    var out = ""
    for n in nodes { out += n + " " }
    return out
}

@entry
public function launch(console: capability Console, arguments: capability Arguments) -> ()
effects { console.write<console> process.arguments.count<arguments> process.arguments.get<arguments> }
{
    var graph: Map<Text, List<Text>> = [
        "a": ["b", "c"],
        "b": ["d"],
        "c": ["d", "a"],
        "d": [],
        "e": ["a", "f"],
        "f": ["e"],
    ]
    // Extra arguments add edges: from, to, from, to...
    let total = arguments.count()
    var i = 1
    while i + 1 < total decreases { total - i } {
        match (arguments.get(i), arguments.get(i + 1)) {
            (some(from), some(to)) => {
                if get(graph, from) == Option.none { graph[from] = [] }
                graph[from] += [to]
            }
            _ => {}
        }
        i += 2
    }
    let start = match arguments.get(0) {
        some(text) => text
        none => "a"
    }
    let found = reachable(graph, start)
    console.write("from " + start + ": " + show(found) + "(" + to_text(length(found)) + " of " + to_text(length(graph)) + ")\n")
    let missing = count (node, _) in graph { !(any r in found { r == node }) }
    console.write("unreachable: " + to_text(missing) + "\n")
}
