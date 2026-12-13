module contracts.internal

record Hidden {
    value: Int64,
}

function reveal(hidden: Hidden) -> Int64 effects { pure } {
    return hidden.value
}
