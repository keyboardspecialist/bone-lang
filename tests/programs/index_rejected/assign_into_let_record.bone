module programs.index_rejected.assign_into_let_record

record Basket { items: List<Int64> }

@entry
public function launch(a: Int64) -> Int64 effects { pure } {
    let basket = Basket { items = [a] }
    basket.items[0] = 2
    return a
}
