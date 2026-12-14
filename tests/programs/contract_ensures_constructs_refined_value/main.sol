module programs.contract_ensures_constructs_refined_value

type Positive = refined Int64 where self > 0

@entry
public function launch(value: Int64) -> Int64 effects { pure } ensures {
    Positive(result) == Positive(result)
} {
    return value
}
