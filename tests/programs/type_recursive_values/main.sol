module programs.type_recursive_values.main

enum List {
    nil,
    cons(head: Int64, tail: List),
}

record Box<T> {
    value: T,
}

record Tree {
    value: Int64,
    left: Option<Tree>,
    right: Option<Box<Tree>>,
}

function sum(list: List) -> Int64 effects { pure } {
    return match list {
        nil => 0
        cons(head, tail) => head + sum(tail)
    }
}

function total(tree: Tree) -> Int64 effects { pure } {
    let left = match tree.left {
        some(child) => total(child)
        none => 0
    }
    let right = match tree.right {
        some(child) => total(child.value)
        none => 0
    }
    return tree.value + left + right
}

function leaf(value: Int64) -> Tree effects { pure } {
    return Tree { value = value, left = Option.none, right = Option.none }
}

/// The value main prints.
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let list = List.cons(a, List.cons(b, List.nil))
    let tree = Tree {
        value = a,
        left = Option.some(leaf(b)),
        right = Option.some(Box { value = leaf(100) }),
    }
    return sum(list) * 1000 + total(tree)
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
