module programs.legacy_refined_cross_type_equality_rejected

type Left = refined Int64 where self > 0
type Right = refined Int64 where self > 0

@entry
public function launch() -> Int64 effects { pure } {
    let left = Left(1)
    let right = Right(1)
    if left == right { return 42 } else { return 0 }
}
