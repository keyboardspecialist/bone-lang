module programs.map_rejected.function_value

function twice(x: Int64) -> Int64 effects { pure } { return x * 2 }

@entry
public function launch(n: Int64) -> Int64 effects { pure } {
    let m = [1: twice]
    return n
}
