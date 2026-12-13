module programs.refined_argument_before_check

type Small = refined Int64 where self < 10

@entry
public function launch(a: Int64, b: Int64) -> Int64 effects { pure } {
    let value = Small(100 / a + b)
    return 1
}
