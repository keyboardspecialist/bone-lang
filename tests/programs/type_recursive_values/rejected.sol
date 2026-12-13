module programs.type_recursive_values.rejected

record Node {
    value: Int64,
    next: Node,
}

record A {
    b: B,
}

record B {
    pair: (Int64, A),
}

record Holder {
    a: A,
}

record Box<T> {
    value: T,
}

record Boxed {
    inner: Box<Boxed>,
}

enum Endless {
    more(rest: Endless),
    again(left: Endless, right: Int64),
}

enum List {
    nil,
    cons(head: Int64, tail: List),
}

record Tree {
    children: Option<Tree>,
    list: List,
}

enum Never {
}

record Empty {
    never: Never,
}

enum Rose<T> {
    leaf(value: T),
    node(left: Box<Rose<T>>, right: Box<Rose<T>>),
}

record Nest<T> {
    inner: Nest<(T, T)>,
}
