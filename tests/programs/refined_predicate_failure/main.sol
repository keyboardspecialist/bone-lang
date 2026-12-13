module programs.refined_predicate_failure

type Ratio = refined Int64 where 100 / self > 1

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let ratio = Ratio(a)
    return b
}
